#!/bin/sh
# Incremental signing/packaging for build-t-apk (2026-12-16):
# a one-line edit used to repay the whole package+sign stage
# (template ~360-520 ms): optimal-parse deflate of every
# entry, three deterministic signatures (v1/v2/v3 -- any
# content change moves all three signed digests, so changed
# content must re-sign), full self-verify, whole-file write.
# Now buildApk reuses, content-addressed in the build cache
# dir (salted with the compiler hash, payload-tagged, a
# corrupt entry is a miss):
#   * per-entry stored bytes + CRC keyed by the entry
#     SHA-256 (also its MANIFEST.MF digest, computed once);
#     unchanged manifest/dex/resources skip deflate, the
#     changed entry deflates from scratch (the optimal
#     parse is global; a block-reuse stream would not be
#     the one-shot stream);
#   * the changed entry's deflate parse prefix (greedy
#     symbols + per-position longest matches at least 260
#     bytes before the first differing byte are provably
#     the fresh-parse decisions; DP repricing and emission
#     still run whole-entry, so the stream is the one-shot
#     stream);
#   * signatures keyed by certificate + signed digest
#     (deterministic RSA PKCS#1 v1.5 / RFC 6979 ECDSA, so
#     a hit is byte-identical to re-signing);
#   * the ZIP file: only changed byte ranges are written
#     over the previous APK at the output path.
# Every leg must be byte-identical to a --no-cache one-shot
# build and pass verify-t-apk; apksigner (when present)
# independently verifies v1+v2+v3. ASTER_TIMING=1 splits
# package+sign into pkg-prep/pkg-entries/pkg-sign-v1/
# pkg-sign-v23/pkg-verify/pkg-write.
# Old-fail: a pre-incr-package binary logs no
# "incremental package" line and no pkg-* timing marks.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-apk-incr-package.XXXXXX")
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
包名 示例.增量打包探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.增量打包探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
cp "$WORK/probe.t" "$WORK/probe.bak"
build_cache() { # build_cache <out.apk> <log>
    ASTER_TIMING=1 "$ASTER" build-t-apk --carrier activity \
        --cache-dir "$WORK/cache" \
        --package com.example.incr_pkg_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$1" > "$2" 2>&1 \
        || { cat "$2"; fail "cached build $1"; }
}
build_oneshot() { # build_oneshot <out.apk> <log>
    "$ASTER" build-t-apk --carrier activity --no-cache \
        --package com.example.incr_pkg_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$1" > "$2" 2>&1 \
        || { cat "$2"; fail "one-shot build $1"; }
}

# Cold cached build: every entry and signature misses,
# bytes == one-shot, EC v1 entry present, timing split.
build_cache "$WORK/app.apk" "$WORK/cold.out"
grep -Eq "incremental package entries 0 hit / [1-9][0-9]* miss, signatures 0 hit / 3 miss" \
    "$WORK/cold.out" \
    || { cat "$WORK/cold.out"; fail "cold build not all-miss incremental package"; }
for stage in pkg-prep pkg-entries pkg-sign-v1 pkg-sign-v23 pkg-verify pkg-write; do
    grep -q "aster timing: $stage" "$WORK/cold.out" \
        || fail "ASTER_TIMING=1 printed no $stage mark"
done
python3 - "$WORK/app.apk" <<'PY' || fail "cold APK lacks META-INF/CERT.EC (EC default)"
import sys, zipfile
names = zipfile.ZipFile(sys.argv[1]).namelist()
assert "META-INF/CERT.EC" in names, names
assert "META-INF/MANIFEST.MF" in names and "META-INF/CERT.SF" in names
PY
build_oneshot "$WORK/oneshot.apk" "$WORK/oneshot.out"
[ "$(sha "$WORK/app.apk")" = "$(sha "$WORK/oneshot.apk")" ] \
    || fail "cold cached APK differs from one-shot APK"
"$ASTER" verify-t-apk "$WORK/app.apk" > "$WORK/cold.verify" 2>&1 \
    || { cat "$WORK/cold.verify"; fail "cold APK verify"; }
cp "$WORK/app.apk" "$WORK/cold.apk"
pass "cold: entries/signatures all miss, EC v1+v2+v3, byte-identical to one-shot, verify PASS"

# One-line string edit, same output path: unchanged entries
# (manifest, dex) hit, all three signatures re-sign (their
# digests moved), the ZIP write touches fewer bytes than
# the whole file, bytes == edited one-shot.
sed 's/"hi"/"yo"/' "$WORK/probe.bak" > "$WORK/probe.t"
build_cache "$WORK/app.apk" "$WORK/edit.out"
grep -Eq "incremental package entries [2-9][0-9]* hit / [1-9][0-9]* miss, signatures 0 hit / 3 miss" \
    "$WORK/edit.out" \
    || { cat "$WORK/edit.out"; fail "edit build did not reuse unchanged entries / re-sign"; }
zip_bytes=$(sed -n 's/.*zip write [0-9]* ranges \([0-9]*\) bytes.*/\1/p' \
    "$WORK/edit.out" | head -1)
apk_bytes=$(stat -c%s "$WORK/app.apk")
[ -n "$zip_bytes" ] && [ "$zip_bytes" -lt "$apk_bytes" ] \
    || fail "edit zip write $zip_bytes bytes not smaller than APK $apk_bytes"
build_oneshot "$WORK/edit-oneshot.apk" "$WORK/edit-oneshot.out"
[ "$(sha "$WORK/app.apk")" = "$(sha "$WORK/edit-oneshot.apk")" ] \
    || fail "edited incremental APK differs from one-shot"
"$ASTER" verify-t-apk "$WORK/app.apk" > "$WORK/edit.verify" 2>&1 \
    || { cat "$WORK/edit.verify"; fail "edited APK verify"; }
cp "$WORK/app.apk" "$WORK/edit.apk"
echo "edit zip write $zip_bytes of $apk_bytes bytes"
pass "one-line edit: unchanged entries hit, 3 re-signs, partial zip write, byte-identical, verify PASS"

# Evict only the whole-APK package cache: the same inputs
# must now be answered entirely by the entry + signature
# caches (no deflate, no signing), byte-identically.
rm -f "$WORK/cache"/package-*.bin
build_cache "$WORK/app.apk" "$WORK/evict.out"
grep -Eq "incremental package entries [1-9][0-9]* hit / 0 miss, signatures 3 hit / 0 miss" \
    "$WORK/evict.out" \
    || { cat "$WORK/evict.out"; fail "package-evicted rebuild did not fully hit entry/signature caches"; }
[ "$(sha "$WORK/app.apk")" = "$(sha "$WORK/edit.apk")" ] \
    || fail "package-evicted APK differs"
pass "package cache evicted: entries + signatures fully hit, byte-identical"

# Corrupt every incremental entry: recompute, never a wrong
# package.
python3 - "$WORK/cache" <<'PY'
import glob, sys
for path in glob.glob(sys.argv[1] + "/pkg-*.bin"):
    data = bytearray(open(path, "rb").read())
    if len(data) > 100:
        data[100] ^= 0xFF
    open(path, "wb").write(data)
PY
rm -f "$WORK/cache"/package-*.bin
build_cache "$WORK/app.apk" "$WORK/corrupt.out"
[ "$(sha "$WORK/app.apk")" = "$(sha "$WORK/edit.apk")" ] \
    || fail "corrupt incremental cache APK differs"
"$ASTER" verify-t-apk "$WORK/app.apk" > "$WORK/corrupt.verify" 2>&1 \
    || { cat "$WORK/corrupt.verify"; fail "corrupt-cache APK verify"; }
pass "corrupt entry/signature cache entries recompute to identical bytes"

# Independent verification: apksigner must accept v1+v2+v3
# when it is available on this host. --min-sdk-version 21
# forces the v1 check: at the manifest minSdk (26)
# apksigner skips v1 entirely and reports it false, and
# below 19 signed attributes are broken by platform bug.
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

# Template leg: 79-file stdlib + 弹出提示 window. Cold,
# one-line Toast edit (same output path), one-shot compare.
# Timings printed for the record, not asserted (host
# variance); the hit/miss log is the mechanism proof.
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
        --package com.example.incr_pkg_template --label tmpl \
        --so-name tmpl $STDLIB79 "$WORK/tmpl.t" \
        -o "$2" > "$3" 2>&1 \
        || { cat "$3"; fail "template build $2"; }
}
start=$(date +%s.%N)
build_tmpl "--cache-dir $WORK/tmpl-cache" "$WORK/tmpl.apk" "$WORK/tmpl-cold.out"
end=$(date +%s.%N)
echo "template cold wall $(echo "$end $start" | awk '{printf "%.3f", $1-$2}')s size $(stat -c%s "$WORK/tmpl.apk")"
grep -E "aster timing: (package|pkg-)|incremental package" "$WORK/tmpl-cold.out" || true
sed -i 's/你好，结绳/你好，世界/' "$WORK/tmpl.t"
start=$(date +%s.%N)
build_tmpl "--cache-dir $WORK/tmpl-cache" "$WORK/tmpl.apk" "$WORK/tmpl-edit.out"
end=$(date +%s.%N)
echo "template string-edit wall $(echo "$end $start" | awk '{printf "%.3f", $1-$2}')s size $(stat -c%s "$WORK/tmpl.apk")"
grep -E "aster timing: (package|pkg-)|incremental package" "$WORK/tmpl-edit.out" || true
grep -Eq "incremental package entries [2-9][0-9]* hit" "$WORK/tmpl-edit.out" \
    || { cat "$WORK/tmpl-edit.out"; fail "template edit reused no entries"; }
grep -Eq "libtmpl.so .*deflate-reuse [1-9][0-9]*/" "$WORK/tmpl-edit.out" \
    || { cat "$WORK/tmpl-edit.out"; fail "template edit reused no deflate parse prefix"; }
build_tmpl "--no-cache" "$WORK/tmpl-oneshot.apk" "$WORK/tmpl-oneshot.out"
[ "$(sha "$WORK/tmpl.apk")" = "$(sha "$WORK/tmpl-oneshot.apk")" ] \
    || fail "template edited incremental APK differs from one-shot"
"$ASTER" verify-t-apk "$WORK/tmpl.apk" > "$WORK/tmpl.verify" 2>&1 \
    || { cat "$WORK/tmpl.verify"; fail "template edited verify"; }
if [ -n "$APKSIGNER" ] && [ -x "$APKSIGNER" ]; then
    "$APKSIGNER" verify --verbose --min-sdk-version 21 "$WORK/tmpl.apk" \
        > "$WORK/tmpl-apksigner.out" 2>&1 \
        || { cat "$WORK/tmpl-apksigner.out"; fail "template apksigner verify"; }
    grep -q "Verified using v3 scheme.*: true" "$WORK/tmpl-apksigner.out" \
        || { cat "$WORK/tmpl-apksigner.out"; fail "template apksigner v3"; }
fi
pass "template string edit: entry reuse, byte-identical to one-shot, verify PASS"

# Old-fail: pre-incr-package binary has neither mechanism.
if [ -n "${ASTER_OLD:-}" ]; then
    cp "$WORK/probe.bak" "$WORK/probe.t"
    ASTER_TIMING=1 "$ASTER_OLD" build-t-apk --carrier activity \
        --cache-dir "$WORK/old-cache" \
        --package com.example.incr_pkg_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$WORK/old.apk" > "$WORK/old.out" 2>&1 \
        || { cat "$WORK/old.out"; fail "old binary build"; }
    if grep -q "incremental package" "$WORK/old.out" || \
       grep -q "aster timing: pkg-" "$WORK/old.out"; then
        echo "SKIP: ASTER_OLD already has incremental packaging; old-fail N/A"
    else
        pass "old-fail: pre-incr-package binary has no entry/signature cache or pkg timing split"
    fi
fi
echo "ALL PASS check-t-apk-incr-package"
