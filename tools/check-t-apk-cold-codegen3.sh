#!/bin/sh
# Cold codegen-compile round 3 (2026-12-16): codegen-compile
# was the largest cold stage (741 ms on the template after
# round 2). Profile (gprofng, baseline binary): Sema pointee
# snapshot+join about a third of compileProgram CPU, then
# signature-table build/merge and per-function Codegen
# allocation. Round 3 is allocation and table shape only,
# no semantic change:
#  - Signature tables are flat string-view maps (one slot
#    array per table, keys view Function/Global names,
#    signature values point into those records) built
#    serially; the sliced parallel build merged ~120k
#    unordered_map nodes one rehash at a time. Duplicate-
#    name semantics per table are unchanged (last wins /
#    last-flagged wins / set union).
#  - Sema pointee snapshots are flat entry vectors keyed by
#    Binding pointer instead of two std::map<string,...>
#    per scope per branch/loop; join/restore semantics
#    (including bindings born inside a branch) unchanged,
#    pinned by the join probes below.
#  - Codegen frame-slot tables are direct-indexed optional
#    arrays (inline for small frames), scopes are binding
#    vectors with a lazy hash index past 64 entries, the
#    exprType memo is a 64-cell direct-mapped cache, and
#    resolveName answers a view.
#  - Diagnostic context strings (checkValue/checkPtrSig
#    "what", checkArgument) are built only on the throw
#    path; diagnostic text is byte-identical, pinned below.
#  - Keys land directly in orderedKeys, movedKeys is a flat
#    view set, an empty entries map skips 13k guaranteed-
#    miss lookups, and hashing writers stage in 1 KB
#    instead of reserving 16 KB per key writer.
# Packages must stay byte-identical across cold / hot /
# --no-cache / ASTER_T_JOBS=1 / ASTER_OLD, v1+v2+v3 signing
# and default events untouched. Pure CPU round: no old-fail
# shape; ASTER_OLD asserts byte equality against the
# pre-round binary (the old-fail evidence is the timing
# comparison, not a behaviour difference).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-cc3.XXXXXX")
cleanup() { rm -rf "$WORK"; }
trap cleanup EXIT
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
mkdir -p "$WORK/tmp"
TMPDIR=${TMPDIR:-$WORK/tmp}; export TMPDIR
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }
sha() { sha256sum "$1" | cut -d' ' -f1; }

export ASTER_KEY_DIR="$WORK/keydir"
mkdir -p "$ASTER_KEY_DIR"

cat > "$WORK/leaf.t" <<'EOF'
包名 示例.冷代码探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.冷代码探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
mkdir -p "$WORK/deps"
cp "$REPO/依赖库/androidx/annotation-1.3.0.jar" "$WORK/deps/"
build() { # build <bin> <cache-args> <out.apk> <log>
    ASTER_TIMING=1 "$1" build-t-apk --carrier activity $2 \
        --dependency "$WORK/deps" \
        --package com.example.cold_codegen3_probe \
        --label probe --so-name probe \
        "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 \
        || { cat "$4"; fail "build $3"; }
}

build "$ASTER" "--cache-dir $WORK/cache" "$WORK/cold.apk" "$WORK/cold.out"
for stage in archive-load codegen-compile codegen-store; do
    grep -q "aster timing: $stage" "$WORK/cold.out" \
        || fail "no $stage stage in cold log"
done
ls "$WORK/cache"/program-codegen-*.bin > /dev/null \
    || fail "cold build wrote no program-codegen entry"
ls "$WORK/cache"/archive-body-*.bin > /dev/null \
    || fail "cold build wrote no archive-body entry"
"$ASTER" verify-t-apk "$WORK/cold.apk" > "$WORK/cold.verify" 2>&1 \
    || { cat "$WORK/cold.verify"; fail "cold APK verify"; }
pass "cold: stages present, entries written, verify PASS"

build "$ASTER" "--cache-dir $WORK/cache" "$WORK/hot.apk" "$WORK/hot.out"
grep -Eq "cache program-codegen [1-9][0-9]* hit / 0 miss" \
    "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build did not hit program-codegen"; }
grep -Eq "archive shells [1-9][0-9]* hit / 0 miss" "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build did not hit archive shells"; }
[ "$(sha "$WORK/hot.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "hot APK differs from cold APK"
build "$ASTER" "--no-cache" "$WORK/nocache.apk" "$WORK/nocache.out"
[ "$(sha "$WORK/nocache.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "--no-cache APK differs from cold APK"
ASTER_T_JOBS=1 build "$ASTER" "--cache-dir $WORK/cache-jobs1" \
    "$WORK/jobs1.apk" "$WORK/jobs1.out"
[ "$(sha "$WORK/jobs1.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "ASTER_T_JOBS=1 cold APK differs from parallel cold APK"
pass "hot / --no-cache / jobs=1 cold byte-identical"

# Corrupt the interned program-codegen payload and every
# archive-body entry, evict D8: both fail closed to a
# recompute / source re-read with identical bytes.
python3 - "$WORK/cache" <<'PY'
import glob, sys
for pattern in ("program-codegen-*.bin", "archive-body-*.bin"):
    for path in glob.glob(sys.argv[1] + "/" + pattern):
        data = bytearray(open(path, "rb").read())
        if len(data) > 200:
            data[200] ^= 0xFF
        open(path, "wb").write(data)
PY
rm -f "$WORK/cache"/d8-*.bin
build "$ASTER" "--cache-dir $WORK/cache" "$WORK/corrupt.apk" \
    "$WORK/corrupt.out"
[ "$(sha "$WORK/corrupt.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "corrupt-payload rebuild APK differs from cold APK"
pass "corrupt program-codegen + archive-body recomputes identical"

# Signature-table probes (.ast): the hash tables must answer
# exactly what the trees did, including the suggestion
# tie-break (alphb declared first, alpha wins by sort order)
# and the const-global table.
probe_ok() { # probe_ok <name> <file>
    "$ASTER" build-obj "$2" -o "$WORK/$1.o" > "$WORK/$1.out" 2>&1 \
        || { cat "$WORK/$1.out"; fail "probe $1 should compile"; }
}
probe_err() { # probe_err <name> <file> <expected-substring>
    if "$ASTER" build-obj "$2" -o "$WORK/$1.o" > "$WORK/$1.out" 2>&1; then
        fail "probe $1 should be rejected"
    fi
    grep -q "$3" "$WORK/$1.out" \
        || { cat "$WORK/$1.out"; fail "probe $1 diagnostic lacks '$3'"; }
}
cat > "$WORK/sig.ast" <<'EOF'
let arr : i32[4] = 0;
let flag : bool = true;
let counter : i64 = 7;
const limit : i32 = 10;
fn inc(x : i32) : i32 { return x + 1; }
fn apply(f : fn(i32) : i32, v : i32) : i32 { return f(v); }
fn getarr() : ptr { return arr; }
fn main() : i32 {
    arr[2] = 5;
    let s : i32 = apply(inc, arr[2]);
    if (flag) { s = s + limit; }
    return s + i32(counter);
}
EOF
probe_ok sig "$WORK/sig.ast"
cat > "$WORK/tie-var.ast" <<'EOF'
fn alphb() : i32 { return 2; }
fn alpha() : i32 { return 1; }
fn main() : i32 { return alphx; }
EOF
probe_err tie-var "$WORK/tie-var.ast" "did you mean 'alpha'"
cat > "$WORK/tie-call.ast" <<'EOF'
fn alphb() : i32 { return 2; }
fn alpha() : i32 { return 1; }
fn main() : i32 { return alphx(); }
EOF
probe_err tie-call "$WORK/tie-call.ast" "did you mean 'alpha'"
cat > "$WORK/const.ast" <<'EOF'
const limit : i32 = 10;
fn main() : i32 { limit = 3; return limit; }
EOF
probe_err const "$WORK/const.ast" "cannot assign to a const: limit"
pass "signature tables + suggestion tie-break + const probes"


# Pointee snapshot/join probes (round 3 flat snapshots):
# the track a branch join keeps, drops to unknown, or a
# loop preserves must answer exactly as the map form did.
cat > "$WORK/join-err.ast" <<'EOF'
type Cb = fn(i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn test(c: i32): i32 {
    let fp: Cb = inc;
    let arr: ptr<ptr>[2] = 0;
    if (c == 1) { arr[0] = &fp; } else { arr[0] = &fp; }
    *arr[0] = inc2;
    return fp(41);
}
fn main(): i32 { return test(1); }
EOF
probe_err join-err "$WORK/join-err.ast" \
    "type mismatch assigning through a pointer: expected fn(i32) : i32, got fn(i32, i32) : i32"
cat > "$WORK/join-unknown.ast" <<'EOF'
type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn test(c: i32): i32 {
    let fp: Cb = inc;
    let fp2: Cb2 = inc2;
    let arr: ptr<ptr>[2] = 0;
    if (c == 1) { arr[0] = &fp; } else { arr[0] = &fp2; }
    *arr[0] = inc2;
    return 0;
}
fn main(): i32 { return test(1); }
EOF
probe_ok join-unknown "$WORK/join-unknown.ast"
cat > "$WORK/while-err.ast" <<'EOF'
type Cb = fn(i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn test(c: i32): i32 {
    let fp: Cb = inc;
    let arr: ptr<ptr>[2] = 0;
    arr[0] = &fp;
    while (c > 0) { c = c - 1; }
    *arr[0] = inc2;
    return fp(41);
}
fn main(): i32 { return test(1); }
EOF
probe_err while-err "$WORK/while-err.ast" \
    "type mismatch assigning through a pointer: expected fn(i32) : i32, got fn(i32, i32) : i32"
cat > "$WORK/switch-err.ast" <<'EOF'
type Cb = fn(i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn test(c: i32): i32 {
    let fp: Cb = inc;
    let arr: ptr<ptr>[2] = 0;
    arr[0] = &fp;
    switch (c) { case 1: c = 2; }
    *arr[0] = inc2;
    return fp(41);
}
fn main(): i32 { return test(1); }
EOF
probe_err switch-err "$WORK/switch-err.ast" \
    "type mismatch assigning through a pointer: expected fn(i32) : i32, got fn(i32, i32) : i32"
cat > "$WORK/for-ok.ast" <<'EOF'
type Cb = fn(i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn main(): i32 {
    let fp: Cb = inc;
    let arr: ptr<ptr>[2] = 0;
    arr[0] = &fp;
    let s: i32 = 0;
    for (let k: i32 = 0; k < 3; k = k + 1) { s = s + k; }
    *arr[0] = inc;
    return fp(41) + s;
}
EOF
probe_ok for-ok "$WORK/for-ok.ast"
pass "pointee join probes (if/while/switch/for, kept + unknown)"

# Lazy diagnostic strings: text byte-identical.
cat > "$WORK/diag-arg.ast" <<'EOF'
fn take(x: i32): i32 { return x; }
fn main(): i32 { return take(true); }
EOF
probe_err diag-arg "$WORK/diag-arg.ast" \
    "argument type mismatch calling take at argument 1: expected i32"
cat > "$WORK/diag-let.ast" <<'EOF'
struct P { a: i32, b: i32 }
fn main(): i32 { let p: P = 3; return 0; }
EOF
probe_err diag-let "$WORK/diag-let.ast" \
    "type mismatch initializing 'p': expected P, got i32"
cat > "$WORK/diag-assign.ast" <<'EOF'
struct P { a: i32, b: i32 }
fn main(): i32 { let p: P = P { 1, 2 }; p = 3; return 0; }
EOF
probe_err diag-assign "$WORK/diag-assign.ast" \
    "type mismatch assigning variable: p: expected P, got i32"
cat > "$WORK/diag-return.ast" <<'EOF'
struct P { a: i32, b: i32 }
fn f(): P { return 3; }
fn main(): i32 { return 0; }
EOF
probe_err diag-return "$WORK/diag-return.ast" \
    "return type mismatch in function f: expected P, got i32"
pass "diagnostic text probes (argument/let/assign/return)"

# Template leg: 79-file stdlib + 弹出提示 window, cold then
# hot byte-identical, verify + independent apksigner
# v1+v2+v3. Timings printed for the record, not asserted.
cat > "$WORK/tmpl.t" <<'EOF'
类 启动窗口 : 窗口
	事件 启动窗口:创建完毕()
		弹出提示([[你好，结绳！]], 真)
	结束 事件
结束 类
EOF
STDLIB79=$(find "$REPO/stdlib-t" -name '*.t' | sort)
build_tmpl() { # build_tmpl <bin> <cache-args> <out.apk> <log>
    ASTER_TIMING=1 "$1" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        $2 \
        --package com.example.cold_codegen3_template \
        --label tmpl --so-name tmpl $STDLIB79 "$WORK/tmpl.t" \
        -o "$3" > "$4" 2>&1 \
        || { cat "$4"; fail "template build $3"; }
}
build_tmpl "$ASTER" "--cache-dir $WORK/tmpl-cache" \
    "$WORK/tmpl-cold.apk" "$WORK/tmpl-cold.out"
grep -q "aster timing: codegen-compile" "$WORK/tmpl-cold.out" \
    || fail "template cold log lacks codegen-compile stage"
grep -Eq "cache program-codegen 0 hit / [1-9][0-9]* miss" \
    "$WORK/tmpl-cold.out" \
    || fail "template cold did not miss program-codegen"
build_tmpl "$ASTER" "--cache-dir $WORK/tmpl-cache" \
    "$WORK/tmpl-hot.apk" "$WORK/tmpl-hot.out"
[ "$(sha "$WORK/tmpl-hot.apk")" = "$(sha "$WORK/tmpl-cold.apk")" ] \
    || fail "template hot APK differs from cold"
"$ASTER" verify-t-apk "$WORK/tmpl-cold.apk" \
    > "$WORK/tmpl.verify" 2>&1 \
    || { cat "$WORK/tmpl.verify"; fail "template verify"; }
echo "template cold size $(stat -c%s "$WORK/tmpl-cold.apk") sha $(sha "$WORK/tmpl-cold.apk") load $(cut -d' ' -f1-3 /proc/loadavg)"
grep "aster timing: codegen-compile" "$WORK/tmpl-cold.out" || true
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
    "$APKSIGNER" verify --verbose --min-sdk-version 21 \
        "$WORK/tmpl-cold.apk" > "$WORK/tmpl-apksigner.out" 2>&1 \
        || { cat "$WORK/tmpl-apksigner.out"; fail "template apksigner verify"; }
    for v in v1 v2 v3; do
        grep -q "Verified using $v scheme.*: true" \
            "$WORK/tmpl-apksigner.out" \
            || { cat "$WORK/tmpl-apksigner.out"; fail "template apksigner $v"; }
    done
    pass "template cold/hot byte-identical, verify PASS, apksigner v1+v2+v3"
else
    echo "SKIP: apksigner not found on this host"
    pass "template cold/hot byte-identical, verify PASS"
fi

if [ -n "${ASTER_OLD:-}" ]; then
    build "$ASTER_OLD" "--cache-dir $WORK/cache-old" \
        "$WORK/old-cold.apk" "$WORK/old-cold.out"
    build "$ASTER_OLD" "--cache-dir $WORK/cache-old" \
        "$WORK/old-hot.apk" "$WORK/old-hot.out"
    [ "$(sha "$WORK/old-cold.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "ASTER_OLD cold APK differs from new cold APK"
    [ "$(sha "$WORK/old-hot.apk")" = "$(sha "$WORK/hot.apk")" ] \
        || fail "ASTER_OLD hot APK differs from new hot APK"
    build_tmpl "$ASTER_OLD" "--cache-dir $WORK/tmpl-cache-old" \
        "$WORK/tmpl-old-cold.apk" "$WORK/tmpl-old-cold.out"
    [ "$(sha "$WORK/tmpl-old-cold.apk")" = "$(sha "$WORK/tmpl-cold.apk")" ] \
        || fail "ASTER_OLD template cold APK differs from new"
    grep "aster timing: codegen-compile" "$WORK/tmpl-old-cold.out" || true
    pass "ASTER_OLD byte-identical cold+hot+template (pure CPU round)"
fi
echo "ALL PASS check-t-apk-cold-codegen3"
