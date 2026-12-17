#!/bin/sh
# Cold bootstrap-parse body round (2026-12-16): on the
# template cold build bootstrap-parse was 559 ms, the
# Parser constructor (Lexer) plus parse() over the ~4.7 MB /
# 1.08M-token synthesised bootstrap TU. Profile (SIGPROF
# sampling on the dumped bootstrap source): the token
# vector's single realloc move-constructing ~933k Tokens
# was ~17% (reserve was size()/5 = 933k < 1.08M tokens),
# malloc/free ~15%, the unordered_map name indexes ~35k
# node+key-copy allocations, and per-identifier string
# compares / per-number stoull copies behind them.
# Allocation/index/string shape only, no semantic change:
#  - Lexer reserves size()/4 tokens; identifier keywords
#    dispatch on the source span (ASCII ranges, no isalpha,
#    no string built before the keyword test); number
#    tokens are one span scan instead of char-by-char
#    appends; tokens emplace in place (punctuation with a
#    known length) instead of a temporary Token move.
#  - Parser name indexes are a flat open-addressing table
#    with string_view keys into the reserved
#    functions/globals vectors (rebuild when the storage
#    moves), replacing unordered_map node+key copies --
#    most keys are "__aster_string_N" past SSO length.
#  - need() and the token locals return/hold references
#    (the token vector's storage never moves during a
#    parse); unsignedLiteral scans the token text in place
#    (same acceptance, same diagnostics, overflow wording
#    included) instead of three copies plus std::stoull;
#    numeric suffix shape reads the tail bytes.
#  - Context-keyword spelling tests (sizeof/len/f64/f32/
#    i8/i16/static/tls) are length+memcmp; empty
#    struct/enum/alias/enum-const tables skip their tree
#    walks (the bootstrap TU declares none of them);
#    "__aster_string_N" is built in place; call args and
#    the ten parallel function-param vectors reserve once.
# Packages must stay byte-identical across cold / hot /
# --no-cache / ASTER_T_JOBS=1 / ASTER_OLD, and the stored
# bootstrap cache payload must match ASTER_OLD's byte for
# byte. v1+v2+v3 signing and default events untouched.
# Pure CPU round: no old-fail shape; ASTER_OLD asserts byte
# equality against the pre-round binary, and the .ast
# probes below pin the parser paths this round touched
# (numeric literals and their diagnostics, enum/struct/
# alias tables, duplicate/conflict checks, static/tls,
# include supersede) so a semantic slip fails here.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-cb3.XXXXXX")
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
sha() { sha256sum "$1" | cut -d' ' -f1; }
bootstrap_entry() { # bootstrap_entry <cache-dir>
    set -- "$1"/bootstrap-*.bin
    [ $# -eq 1 ] && [ -f "$1" ] \
        || fail "expected exactly one bootstrap entry in $1"
    echo "$1"
}

export ASTER_KEY_DIR="$WORK/keydir"
mkdir -p "$ASTER_KEY_DIR"

cat > "$WORK/leaf.t" <<'EOF'
包名 示例.冷解析探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
# Many distinct string literals so the bootstrap string
# globals and the name index carry real entries, plus a
# repeated literal for the dedup path.
{
    echo '包名 示例.冷解析探针'
    echo '类 主窗口'
    echo '    事件 主窗口:创建完毕()'
    echo '        显示问候("hi")'
    i=1
    while [ $i -le 40 ]; do
        echo "        显示问候([[字符串字面量编号 $i abcdefghij]])"
        i=$((i + 1))
    done
    echo '        显示问候("hi")'
    echo '        变量 红 : 整数 = 颜色工具.取红(16711680)'
    echo '    结束 事件'
    echo '结束 类'
} > "$WORK/probe.t"
build() { # build <bin> <extra-flags> <out.apk> <log>
    ASTER_TIMING=1 "$1" build-t-apk --carrier activity $2 \
        --package com.example.cold_bootstrap3_probe \
        --label probe --so-name probe \
        "$WORK/leaf.t" "$WORK/probe.t" -o "$3" > "$4" 2>&1 \
        || { cat "$4"; fail "build $3"; }
}

build "$ASTER" "--cache-dir $WORK/cache" "$WORK/cold.apk" "$WORK/cold.out"
grep -q "aster timing: bootstrap-parse " "$WORK/cold.out" \
    || fail "no bootstrap-parse stage in cold log"
grep -q "cache program-codegen 0 hit" "$WORK/cold.out" \
    || fail "cold build did not miss every codegen entry"
build "$ASTER" "--cache-dir $WORK/cache" "$WORK/hot.apk" "$WORK/hot.out"
grep -q "cache bootstrap hit (segmented" "$WORK/hot.out" \
    || fail "hot build did not take segmented bootstrap hit"
[ "$(sha "$WORK/hot.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "hot APK differs from cold APK"
build "$ASTER" "--no-cache" "$WORK/nocache.apk" "$WORK/nocache.out"
[ "$(sha "$WORK/nocache.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "--no-cache APK differs from cached APK"
ASTER_T_JOBS=1 build "$ASTER" "--cache-dir $WORK/cache-j1" \
    "$WORK/j1.apk" "$WORK/j1.out"
[ "$(sha "$WORK/j1.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "ASTER_T_JOBS=1 cold APK differs from parallel cold APK"
cmp "$(bootstrap_entry "$WORK/cache")" \
    "$(bootstrap_entry "$WORK/cache-j1")" \
    || fail "ASTER_T_JOBS=1 bootstrap payload differs from parallel"
"$ASTER" verify-t-apk "$WORK/hot.apk" > "$WORK/hot.verify" 2>&1 \
    || { cat "$WORK/hot.verify"; fail "hot APK verify"; }
pass "cold/hot/--no-cache/jobs=1 byte-identical APK+bootstrap payload, segmented hit, verify PASS"

# Parser probes (.ast): every path this round touched must
# answer exactly what it answered before.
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
# Numeric literals: hex/binary/underscore/suffix/float and
# the in-place unsignedLiteral scan.
cat > "$WORK/num.ast" <<'EOF'
let a : i64 = 0xFF_FF;
let b : i32 = 0b1010_0101;
let c : i32 = 1_000_000;
let d : u32 = 0xFFFFFFFFu;
let e : i64 = 9223372036854775807l;
let f : u64 = 18446744073709551615ul;
let g : u64 = 18446744073709551615;
let h : i32[0x10] = 0;
fn main() : i32 {
    let x : f64 = 1.5e3;
    let y : f32 = f32(x);
    return a + b + c + i32(d) + h[15] + i32(y);
}
EOF
probe_ok num "$WORK/num.ast"
cat > "$WORK/num-overflow.ast" <<'EOF'
let a : u64 = 18446744073709551616;
fn main() : i32 { return 0; }
EOF
probe_err num-overflow "$WORK/num-overflow.ast" \
    "integer literal is too large"
cat > "$WORK/num-sep.ast" <<'EOF'
fn main() : i32 { return 1__2; }
EOF
probe_err num-sep "$WORK/num-sep.ast" \
    "digit separator '_' must be between two digits"
cat > "$WORK/num-suffix.ast" <<'EOF'
fn main() : i32 { return 1uu; }
EOF
probe_err num-suffix "$WORK/num-suffix.ast" \
    "invalid numeric suffix 'uu'"
cat > "$WORK/num-exp.ast" <<'EOF'
fn main() : i32 { return 1e; }
EOF
probe_err num-exp "$WORK/num-exp.ast" \
    "malformed exponent in a numeric literal"
cat > "$WORK/num-hexempty.ast" <<'EOF'
fn main() : i32 { return 0x; }
EOF
probe_err num-hexempty "$WORK/num-hexempty.ast" \
    "hexadecimal literal has no digits"
cat > "$WORK/num-binempty.ast" <<'EOF'
fn main() : i32 { return 0b; }
EOF
probe_err num-binempty "$WORK/num-binempty.ast" \
    "binary literal has no digits"
cat > "$WORK/num-u32range.ast" <<'EOF'
fn main() : i32 { let x : u32 = 4294967296u; return i32(x); }
EOF
probe_err num-u32range "$WORK/num-u32range.ast" \
    "u32 literal out of range"
pass "numeric literal probes + diagnostics"

# Tag tables: struct/enum/alias/enum-const, context
# keywords i8/i16/f64 as types, casts and plain variables.
cat > "$WORK/tags.ast" <<'EOF'
struct Point { x: i32, y: i32 }
enum Color { Red, Green = 5, Blue }
type P = Point;
type Score = i32;
let origin : P = P { 1, 2 };
let shade : Color = Blue;
fn main() : i32 {
    let i8 : i32 = 3;
    let a : i8 = i8(i8 + 1);
    let b : i16 = i16(300);
    let c : f64 = f64(2);
    let s : Score = Green;
    return origin.x + shade + a + b + s + i32(c);
}
EOF
probe_ok tags "$WORK/tags.ast"
cat > "$WORK/tag-conflict1.ast" <<'EOF'
struct Thing { x: i32 }
let Thing : i32 = 1;
fn main() : i32 { return Thing; }
EOF
probe_err tag-conflict1 "$WORK/tag-conflict1.ast" \
    "global variable name conflicts with a struct: Thing"
cat > "$WORK/tag-conflict2.ast" <<'EOF'
let Thing : i32 = 1;
struct Thing { x: i32 }
fn main() : i32 { return Thing; }
EOF
probe_err tag-conflict2 "$WORK/tag-conflict2.ast" \
    "struct name conflicts with a global variable: Thing"
cat > "$WORK/dup-fn.ast" <<'EOF'
fn f() : i32 { return 1; }
fn f() : i32 { return 2; }
fn main() : i32 { return f(); }
EOF
probe_err dup-fn "$WORK/dup-fn.ast" \
    "duplicate function declaration: f"
cat > "$WORK/dup-gl.ast" <<'EOF'
let x : i32 = 1;
let x : i32 = 2;
fn main() : i32 { return x; }
EOF
probe_err dup-gl "$WORK/dup-gl.ast" \
    "duplicate global variable: x"
cat > "$WORK/gl-fn-conflict.ast" <<'EOF'
fn thing() : i32 { return 1; }
let thing : i32 = 2;
fn main() : i32 { return thing; }
EOF
probe_err gl-fn-conflict "$WORK/gl-fn-conflict.ast" \
    "global variable conflicts with function: thing"
pass "tag table + duplicate/conflict probes"

# static let / tls / sizeof-len / string globals: the
# name-index and context-keyword paths.
cat > "$WORK/misc.ast" <<'EOF'
tls let counter : i32 = 7;
let msg : ptr = "hello";
fn bump() : i32 {
    static let n : i32 = 40;
    n = n + 1;
    return n;
}
fn main() : i32 {
    let arr : i32[4] = 0;
    return bump() + counter + len(i32[4]) + sizeof(i32) + len(arr);
}
EOF
probe_ok misc "$WORK/misc.ast"
# include supersede: a local definition wins over the
# included declaration (dropIncluded + index rebuild).
cat > "$WORK/inc.ast" <<'EOF'
fn helper() : i32 { return 1; }
let shared : i32 = 3;
EOF
cat > "$WORK/inc-main.ast" <<'EOF'
include "inc.ast";
fn helper() : i32 { return 2; }
fn main() : i32 { return helper() + shared; }
EOF
probe_ok inc-main "$WORK/inc-main.ast"
pass "static/tls/sizeof-len/include probes"

if [ -n "${ASTER_OLD:-}" ]; then
    build "$ASTER_OLD" "--cache-dir $WORK/cache-old" \
        "$WORK/old-cold.apk" "$WORK/old-cold.out"
    build "$ASTER_OLD" "--cache-dir $WORK/cache-old" \
        "$WORK/old-hot.apk" "$WORK/old-hot.out"
    [ "$(sha "$WORK/old-cold.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "ASTER_OLD cold APK differs from new cold APK"
    [ "$(sha "$WORK/old-hot.apk")" = "$(sha "$WORK/hot.apk")" ] \
        || fail "ASTER_OLD hot APK differs from new hot APK"
    cmp "$(bootstrap_entry "$WORK/cache-old")" \
        "$(bootstrap_entry "$WORK/cache")" \
        || fail "bootstrap cache payload differs from ASTER_OLD"
    pass "ASTER_OLD byte-identical cold+hot APK and bootstrap payload (pure CPU round)"
fi
echo "ALL PASS check-t-apk-cold-bootstrap3"
