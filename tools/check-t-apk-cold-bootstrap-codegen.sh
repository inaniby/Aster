#!/bin/sh
# Cold bootstrap-parse / codegen-compile round (2026-12-16):
#  - Parser name indexes replace the per-declaration linear
#    duplicate scans and the final globals x functions
#    conflict pass (the bulk of bootstrap-parse on the
#    synthesised bootstrap TU: 4,808 functions, 30,760
#    globals, mostly string literals).
#  - Lexer: token-vector reserve, identifier/string span
#    assignment, keyword dispatch by length.
#  - Bootstrap merge: iterative parallel string-rename walk
#    instead of serial std::function recursion; unordered
#    defined-name / rename tables.
#  - compileProgram: codegen cache misses compile in
#    parallel when there are >= 64 of them (cold build:
#    every function misses; a one-line edit keeps the
#    serial loop, so hot/change are untouched). Each worker
#    owns its Sema/Codegen over read-only tables; the
#    diagnostic-file globals are installed on the main
#    thread for the lowest-index failing function before
#    rethrow, matching the serial sticky-on-throw state.
# No semantic change: packages must stay byte-identical to
# cold / hot / --no-cache / ASTER_T_JOBS=1 / ASTER_OLD
# builds, v1+v2+v3 signing and default events untouched.
# There is no old-fail shape for a pure CPU round;
# ASTER_OLD instead asserts byte equality against the
# pre-round binary, and the .ast probes below pin the
# duplicate/conflict diagnostics the index must preserve
# (including include-then-define, where the local
# definition wins over the included declaration).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-cold-bootstrap-codegen.XXXXXX")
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
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

cat > "$WORK/leaf.t" <<'EOF'
包名 示例.引导探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.引导探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
build() { # build <bin> <extra-flags> <out.apk> <log>
    "$1" build-t-apk --carrier activity $2 \
        --package com.example.bootstrap_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" -o "$3" > "$4" 2>&1 \
        || { cat "$4"; fail "build $3"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }

build "$ASTER" "--cache-dir $WORK/cache" "$WORK/cold.apk" "$WORK/cold.out"
grep -q "cache program-codegen 0 hit" "$WORK/cold.out" \
    || fail "cold build did not miss every codegen entry"
build "$ASTER" "--cache-dir $WORK/cache" "$WORK/hot.apk" "$WORK/hot.out"
grep -q "cache bootstrap hit (segmented" "$WORK/hot.out" \
    || fail "hot build did not take segmented bootstrap hit"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/hot.apk")" ] \
    || fail "hot APK differs from cold APK"
build "$ASTER" "--no-cache" "$WORK/nocache.apk" "$WORK/nocache.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/nocache.apk")" ] \
    || fail "--no-cache APK differs from cached APK"
# Serial (1 job) cold build must produce the same bytes as
# the parallel-miss cold build.
ASTER_T_JOBS=1 build "$ASTER" "--cache-dir $WORK/cache-j1" \
    "$WORK/j1.apk" "$WORK/j1.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/j1.apk")" ] \
    || fail "ASTER_T_JOBS=1 cold APK differs from parallel cold APK"
"$ASTER" verify-t-apk "$WORK/hot.apk" > "$WORK/hot.verify" 2>&1 \
    || { cat "$WORK/hot.verify"; fail "hot APK verify"; }
pass "cold/hot/--no-cache/jobs=1 byte-identical, segmented hit, verify PASS"

# Parser name-index diagnostics (.ast probes): duplicate
# global in the scalar and bool branches, duplicate
# function, global/function conflict, and the
# include-then-define rule the index's dirty-rebuild path
# serves. Keyword spellings pin the length dispatch
# (case/u8/u16/continue were the easy ones to drop).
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
cat > "$WORK/dup-global.ast" <<'EOF'
let g : i32 = 1;
let g : i32 = 2;
fn main() : i32 { return g; }
EOF
probe_err dup-global "$WORK/dup-global.ast" "duplicate global variable: g"
cat > "$WORK/dup-bool.ast" <<'EOF'
let g : bool = true;
let g : bool = false;
fn main() : i32 { return 0; }
EOF
probe_err dup-bool "$WORK/dup-bool.ast" "duplicate global variable: g"
cat > "$WORK/dup-fn.ast" <<'EOF'
fn f() : i32 { return 1; }
fn f() : i32 { return 2; }
fn main() : i32 { return f(); }
EOF
probe_err dup-fn "$WORK/dup-fn.ast" "duplicate function declaration: f"
cat > "$WORK/conflict.ast" <<'EOF'
let f : i32 = 1;
fn f() : i32 { return 1; }
fn main() : i32 { return f(); }
EOF
probe_err conflict "$WORK/conflict.ast" \
    "global variable conflicts with function: f"
cat > "$WORK/inc-lib.ast" <<'EOF'
let g : i32 = 7;
fn f() : i32 { return g; }
EOF
cat > "$WORK/inc-main.ast" <<'EOF'
include "inc-lib.ast";
let g : i32 = 9;
fn f() : i32 { return g + 1; }
fn main() : i32 { return f(); }
EOF
probe_ok inc-main "$WORK/inc-main.ast"
cat > "$WORK/keywords.ast" <<'EOF'
let a : u8 = 3;
let b : u16 = 4;
fn f(x : i32) : i32 {
    let s : i32 = 0;
    let i : i32 = 0;
    while (i < x) {
        i = i + 1;
        if (i == 2) { continue; }
        switch (i) {
            case 1: s = s + 10; break;
            default: s = s + 1; break;
        }
    }
    return s + i32(a) + i32(b);
}
fn main() : i32 { return f(3); }
EOF
probe_ok keywords "$WORK/keywords.ast"
cat > "$WORK/strings.ast" <<'EOF'
extern fn puts(s : ptr) : i32;
fn main() : i32 {
    puts("plain");
    puts("with \"escape\" and \\ slash");
    return 0;
}
EOF
probe_ok strings "$WORK/strings.ast"
pass "parser diagnostics + include-define + keywords + string escapes"

if [ -n "${ASTER_OLD:-}" ]; then
    build "$ASTER_OLD" "--cache-dir $WORK/cache-old" \
        "$WORK/old-cold.apk" "$WORK/old-cold.out"
    build "$ASTER_OLD" "--cache-dir $WORK/cache-old" \
        "$WORK/old-hot.apk" "$WORK/old-hot.out"
    [ "$(sha "$WORK/old-cold.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "ASTER_OLD cold APK differs from new cold APK"
    [ "$(sha "$WORK/old-hot.apk")" = "$(sha "$WORK/hot.apk")" ] \
        || fail "ASTER_OLD hot APK differs from new hot APK"
    pass "ASTER_OLD byte-identical cold+hot (pure CPU round)"
fi
echo "ALL PASS check-t-apk-cold-bootstrap-codegen"
