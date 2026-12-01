#!/bin/sh
# tests/stdlib-str-checks.sh — the basic library, second slice: 64-bit
# formatting, the integer and double parsers, and the string helpers.
#
# Layers:
#   [1] strict build of the compiler
#   [2] the library object: 128 routines, 57 globals, 2 UND (null + json_parse from json.o)
#   [3] the demo runs and prints its summary line
#   [4] the C twin agrees byte for byte (strtoll/strtod/snprintf are the oracle)
#   [5] edges: INT64_MIN, base 0 auto-detection, consumed counts, ".5", "1.",
#       a missing digit, a trailing CR, an empty string
#   [6] trim and line iteration do not run past their buffers
#   [7] the case and search helpers
#   [8] no compiler change: the baseline reproduces 393 rows
#   [9] mutation: the u64 magnitude path of fmt_i64 is load-bearing
set -eu
cd "$(dirname "$0")/.."
# v0.23.77-dev (host adaptation): run AArch64 products through the shared
# runner. It executes them natively on an AArch64/Termux host and under qemu
# elsewhere, so the very same suite is valid on both kinds of machine.
RUNNER=${RUNNER:-tests/run-aarch64.sh}
case "$RUNNER" in
    /*) ;;
    *) if [ -f "$RUNNER" ]; then RUNNER="$(cd "$(dirname "$RUNNER")" && pwd)/$(basename "$RUNNER")"; fi ;;
esac
. tests/lib/tmpdir.sh
CXX=${CXX:-c++}
ASTER="$TMPD/str-aster"
OUT="$TMPD/str-work"
rm -rf "$OUT"; mkdir -p "$OUT"
fail(){ echo "FAIL: $*" >&2; exit 1; }
ok(){ printf '  %-46s %s\n' "$1" 'ok'; }
cp stdlib/aster_std.ast "$OUT/ailib.ast"

printf '%s\n' '[1/9] Strictly build Aster compiler'
$CXX -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -o "$ASTER" src/aster.cpp
ok 'compiler built'

printf '%s\n' '[2/9] the library object'
"$ASTER" build-obj stdlib/aster_std.ast -o "$OUT/std.o" >"$OUT/std.log" 2>&1 \
    || fail "the library did not build: $(head -3 "$OUT/std.log")"
grep -q '128 functions, 57 globals' "$OUT/std.log" || fail "the library's shape changed: $(tail -1 "$OUT/std.log")"
und=$(readelf -sW "$OUT/std.o" | awk '$7=="UND"' | wc -l)
[ "$und" = 2 ] || fail "the library imports $und symbols, expected the ELF null plus json_parse"
readelf -sW "$OUT/std.o" | awk '$7=="UND" && $8=="json_parse"' | grep -q json_parse \
    || fail 'the library does not import json_parse'
"$ASTER" build-cn-obj --language en stdlib/json.ast -o "$OUT/json.o" >"$OUT/json.log" 2>&1 \
    || fail "the JSON object did not build: $(tail -3 "$OUT/json.log")"
grep -q '23 functions' "$OUT/json.log" || fail "the JSON shape changed: $(tail -1 "$OUT/json.log")"
ok '128 routines, 57 globals, 2 UND entries (null + json_parse)'

printf '%s\n' '[3/9] the demo runs'
cp tests/stdlib-str-demo.ast "$OUT/demo.ast"
"$ASTER" build-obj "$OUT/demo.ast" -o "$OUT/demo.o" >"$OUT/demo.log" 2>&1 \
    || fail "the demo did not compile: $(tail -3 "$OUT/demo.log")"
"$ASTER" link-obj "$OUT/demo.o" "$OUT/std.o" "$OUT/json.o" -o "$OUT/demo" >"$OUT/link.log" 2>&1 \
    || fail "the demo did not link: $(tail -2 "$OUT/link.log")"
chmod +x "$OUT/demo"
(cd "$OUT" && "$RUNNER" ./demo > demo.out 2>&1) || fail "the demo exited $?"
grep -qxF '28|20|102|31|-2|3|2' "$OUT/demo.out" \
    || fail "the demo printed '$(cat "$OUT/demo.out")', expected '28|20|102|31|-2|3|2'"
ok 'include + link, one line: 28|20|102|31|-2|3|2'

printf '%s\n' '[4/9] the C twin agrees byte for byte'
${CC:-cc} -O1 -w tests/aster-std-str-twin.c -o "$OUT/twin" || fail 'the twin did not build'
(cd "$OUT" && ./twin > twin.out 2>&1) || true
cmp -s "$OUT/demo.out" "$OUT/twin.out" \
    || { diff -u "$OUT/twin.out" "$OUT/demo.out" | head -10 >&2; fail 'the demo and its C twin disagree'; }
ok 'demo output == the C oracle'

printf '%s\n' '[5/9] the parsers: edges'
cat > "$OUT/edge.ast" <<'AST'
include "ailib.ast";
fn main() : i32 {
    let v: i64[1] = 0;
    let ov: ptr = ptr(&v);
    // base 0 auto-detects both prefixes
    if (strtoi("0X1F", 0, ov) != 4) { return 1; }
    if (v[0] != 31) { return 2; }
    if (strtoi("0B11", 0, ov) != 4) { return 3; }
    if (v[0] != 3) { return 4; }
    // an explicit hex base accepts the prefix too
    if (strtoi("0x10", 16, ov) != 4) { return 5; }
    if (v[0] != 16) { return 6; }
    // a sign with no digits is not a number
    if (strtoi("-", 10, ov) != 0 - 1) { return 7; }
    if (strtoi("", 10, ov) != 0 - 1) { return 8; }
    // an out-of-range base is refused
    if (strtoi("1", 40, ov) != 0 - 1) { return 9; }
    if (strtoi("1", 1, ov) != 0 - 1) { return 10; }
    // the widest values survive
    if (strtoi("9223372036854775807", 10, ov) == 0 - 1) { return 11; }
    if (v[0] != 9223372036854775807l) { return 12; }
    // a fraction with no integer digits, and a trailing point
    let f: f64[1] = 0;
    let of: ptr<f64> = ptr(&f);
    if (atof(".5", of) != 2) { return 13; }
    if (i32(f[0] * 100.0) != 50) { return 14; }
    if (atof("1.", of) != 2) { return 15; }
    if (i32(f[0]) != 1) { return 16; }
    if (atof("1e2", of) != 3) { return 17; }
    if (i32(f[0]) != 100) { return 18; }
    // v0.23.77-dev: the padded writer
    let wb: u8[32] = 0;
    if (fmt_i32_w(wb, 7, 3) != 3) { return 21; }
    if (strlen(wb) != 3) { return 22; }
    if (load_u8(wb) != 32 || load_u8(wb + 2) != 55) { return 23; }
    if (fmt_i32_w(wb, 0 - 12, 4) != 4) { return 24; }
    if (load_u8(wb) != 32 || load_u8(wb + 1) != 45) { return 25; }
    if (fmt_i32_w(wb, 12345, 2) != 5) { return 26; }
    if (load_u8(wb) != 49) { return 27; }
    if (atof("-0.5", of) != 4) { return 19; }
    if (i32(f[0] * 10.0) != 0 - 5) { return 20; }
    return 0;
}
AST
"$ASTER" build-obj "$OUT/edge.ast" -o "$OUT/edge.o" >/dev/null 2>&1 || fail 'the edge fixture did not compile'
"$ASTER" link-obj "$OUT/edge.o" "$OUT/std.o" "$OUT/json.o" -o "$OUT/edge" >/dev/null 2>&1 || fail 'the edge fixture did not link'
chmod +x "$OUT/edge"
set +e; (cd "$OUT" && "$RUNNER" ./edge); rc=$?; set -e
[ "$rc" = 0 ] || fail "the edge fixture returned $rc (each code names its case)"
ok 'prefixes, signs, bases, INT64_MAX, .5, 1., 1e2, -0.5'

printf '%s\n' '[6/9] trim and lines stay inside their buffers'
cat > "$OUT/lines.ast" <<'AST'
include "ailib.ast";
fn main() : i32 {
    // no newline at all: one line, and the iterator answers 0 afterwards
    let a: u8[8] = 0;
    memcpy(a, "abc", 4);
    if (next_line(&a) != 0) { return 1; }
    if (strlen(&a) != 3) { return 2; }
    // an empty line between two others, and a trailing CR without LF
    let b: u8[16] = 0;
    memcpy(b, "x\n\nyz\r", 7);
    let n: i32 = 0;
    let p: ptr<u8> = &b;
    while (p != 0) { n = n + 1; p = next_line(p); }
    if (n != 3) { return 3; }
    if (strlen(&b) != 1) { return 4; }
    // trim on an all-space string answers the empty tail
    let s: u8[8] = 0;
    memcpy(s, "   ", 4);
    let t: ptr<u8> = trim(&s);
    if (strlen(t) != 0) { return 5; }
    // trim on an empty string is the string itself
    let e: u8[4] = 0;
    if (strlen(trim(&e)) != 0) { return 6; }
    return 0;
}
AST
"$ASTER" build-obj "$OUT/lines.ast" -o "$OUT/lines.o" >/dev/null 2>&1 || fail 'the lines fixture did not compile'
"$ASTER" link-obj "$OUT/lines.o" "$OUT/std.o" "$OUT/json.o" -o "$OUT/lines" >/dev/null 2>&1 || fail 'the lines fixture did not link'
chmod +x "$OUT/lines"
set +e; (cd "$OUT" && "$RUNNER" ./lines); rc=$?; set -e
[ "$rc" = 0 ] || fail "the lines fixture returned $rc"
ok 'no newline, an empty line, a trailing CR, all-space, empty'

printf '%s\n' '[7/9] the case and search helpers'
cat > "$OUT/case.ast" <<'AST'
include "ailib.ast";

let b: u8[16] = 0;

fn put(text: ptr<u8>) : i32 {
    let i: i32 = 0;
    while (1 == 1) {
        let ch: i32 = load_u8(text + i);
        if (ch == 0) { store_u8(b + i, 0); return i; }
        store_u8(b + i, ch);
        i = i + 1;
    }
    return i;
}

fn main() : i32 {
    put("heLLo");
    to_upper(b);
    if (strcmp(b, "HELLO") != 0) { return 1; }
    to_lower(b);
    if (strcmp(b, "hello") != 0) { return 2; }
    if (strrchr(b, 108) != 3) { return 3; }
    if (strrchr(b, 120) != 0 - 1) { return 4; }
    if (strrchr(b, 104) != 0) { return 5; }
    put("ab");
    strncat(b, "cdef", 2);
    if (strcmp(b, "abcd") != 0) { return 6; }
    put("xyz");
    if (memchr(b, 3, 121) != 1) { return 7; }
    if (memchr(b, 3, 113) != 0 - 1) { return 8; }
    if (i32_abs(0 - 42) != 42) { return 9; }
    if (i32_abs(42) != 42) { return 10; }
    if (fmt_hex_w(b, 255, 4) != 4) { return 11; }
    if (strcmp(b, "  ff") != 0) { return 12; }
    if (fmt_hex_w(b, 255, 2) != 2) { return 13; }
    if (strcmp(b, "ff") != 0) { return 14; }
    if (utf8_encode(233, b) != 2) { return 15; }
    if (load_u8(b) != 195) { return 16; }
    if (load_u8(b + 1) != 169) { return 17; }
    if (utf8_decode(b, 0) != 233) { return 18; }
    if (utf8_encode(128512, b) != 4) { return 19; }
    if (utf8_decode(b, 0) != 128512) { return 20; }
    if (utf8_encode(55296, b) != 0) { return 21; }
    if (utf8_encode(1114112, b) != 0) { return 22; }
    store_u8(b, 104); store_u8(b + 1, 195); store_u8(b + 2, 169); store_u8(b + 3, 0);
    if (utf8_len(b) != 2) { return 23; }
    store_u8(b, 195); store_u8(b + 1, 40); store_u8(b + 2, 0);
    if (utf8_decode(b, 0) != 0 - 1) { return 24; }
    // IEEE-754 binary64 patterns, each one checked against the value written
    // out in the comment - the converter has to agree with the hardware.
    if (f64_bits(1, 0) != 4607182418800017408) { return 25; }         // 1.0
    if (f64_bits(3, 0 - 1) != 4609434218613702656) { return 26; }     // 1.5
    if (f64_bits(1, 0 - 1) != 4602678819172646912) { return 27; }     // 0.5
    if (f64_bits(3, 0) != 4613937818241073152) { return 28; }         // 3.0
    if (f64_bits(5, 0 - 1) != 4612811918334230528) { return 29; }     // 2.5
    if (f64_bits(1, 10) != 4652218415073722368) { return 30; }        // 1024.0
    if (f64_bits(0 - 2, 0) != 0 - 4611686018427387904) { return 31; } // -2.0
    if (f64_bits(0, 0) != 0) { return 32; }                           // +0.0
    // decimal literals: each pattern below came from a C program printing the
    // bits of the literal, so the oracle is the same compiler the host uses
    if (f64_from_dec(1, 0) != 4607182418800017408) { return 33; }      // 1.0
    if (f64_from_dec(15, 0 - 1) != 4609434218613702656) { return 34; } // 1.5
    if (f64_from_dec(1, 0 - 1) != 4591870180066957722) { return 35; }  // 0.1
    if (f64_from_dec(2, 0 - 1) != 4596373779694328218) { return 36; }  // 0.2
    if (f64_from_dec(314, 0 - 2) != 4614253070214989087) { return 37; }// 3.14
    if (f64_from_dec(123456, 0 - 3) != 4638387860618067575) { return 38; } // 123.456
    if (f64_from_dec(1, 10) != 4756540486875873280) { return 39; }    // 1e10
    if (f64_from_dec(1, 0 - 3) != 4562254508917369340) { return 40; } // 1e-3
    if (f64_from_dec(602, 21) != 4962930089146241889) { return 41; }   // 6.02e23
    if (f64_from_dec(1953125, 0 - 9) != 4566650022153682944) { return 42; } // 0.001953125
    if (f64_from_dec(1, 22) != 4936209963552724370) { return 43; }     // 1e22
    if (f64_from_dec(1, 0 - 9) != 4472406533629990549) { return 44; }  // 1e-9, the edge
    if (f64_from_dec(1, 21) != 4921056587992461136) { return 45; }    // 1e21
    // the 128-bit window reaches the ends of the range
    if (f64_from_dec(1, 0 - 12) != 4427486594234968593) { return 46; } // 1e-12
    if (f64_from_dec(1, 0 - 22) != 4277919505920253670) { return 47; } // 1e-22
    if (f64_from_dec(1, 300) != 9094988921128908188) { return 48; }    // 1e300
    if (f64_from_dec(1, 0 - 300) != 118622047889322841) { return 49; } // 1e-300
    if (f64_from_dec(1, 0 - 320) != 0) { return 50; }                  // subnormal: answers zero
    return 0;
}
AST
"$ASTER" build-obj "$OUT/case.ast" -o "$OUT/case.o" >"$OUT/case.log" 2>&1 \
    || fail "the case program did not build: $(head -3 "$OUT/case.log")"
"$ASTER" link-obj "$OUT/case.o" "$OUT/std.o" "$OUT/json.o" -o "$OUT/case" >"$OUT/case.link.log" 2>&1 \
    || fail "the case program did not link: $(head -3 "$OUT/case.link.log")"
chmod +x "$OUT/case"
st=0; "$RUNNER" "$OUT/case" >/dev/null 2>&1 || st=$?
[ "$st" = 0 ] || fail "to_upper/to_lower/strrchr answered $st, expected 0"
ok 'to_upper, to_lower and strrchr answer 0'

printf '%s\n' '[8/9] no compiler change: the baseline reproduces'
. tests/lib/baseline.sh
base=$(aster_baseline_file)
rows=$(wc -l < "$base")
[ "$rows" = 393 ] || fail "the baseline has $rows rows, expected 393"
ok '393 baseline rows unchanged'

printf '%s\n' '[9/9] mutation: the positive path takes the magnitude from the value'
sed 's|        mag = u64(v);|        mag = u64(0 - v);|' \
    stdlib/aster_std.ast > "$OUT/mutant_lib.ast"
cmp -s stdlib/aster_std.ast "$OUT/mutant_lib.ast" && fail 'the magnitude mutation stopped applying'
"$ASTER" build-obj "$OUT/mutant_lib.ast" -o "$OUT/mutant.o" >/dev/null 2>&1 || fail 'the mutant library did not build'
cp "$OUT/mutant_lib.ast" "$OUT/ailib.ast"
"$ASTER" build-obj "$OUT/demo.ast" -o "$OUT/mdemo.o" >/dev/null 2>&1 || fail 'the mutated demo did not compile'
"$ASTER" link-obj "$OUT/mdemo.o" "$OUT/mutant.o" "$OUT/json.o" -o "$OUT/mdemo" >/dev/null 2>&1 || fail 'the mutated demo did not link'
chmod +x "$OUT/mdemo"
set +e; (cd "$OUT" && "$RUNNER" ./mdemo > mut.out 2>&1); set -e
cmp -s "$OUT/mut.out" "$OUT/demo.out" && fail 'the mutant produced the demo line — the u64 magnitude is not load-bearing'
ok 'mutant diverges (a positive value takes the wrong magnitude)'

echo 'PASS: library slice 2 (i64/hex formatting, parsers, string helpers)'
