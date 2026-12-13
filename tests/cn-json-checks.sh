#!/bin/sh
# tests/cn-json-checks.sh — JSON standard library group (spec 4.16).
#
# Follows the cn-*-checks.sh pattern: build std.o with build-obj, build the
# JSON group and the probe driver with build-cn-obj --language en (the JSON
# file holds non-ASCII identifiers, so plain build-obj refuses it), link the
# three objects and run the probe under qemu. Every build is strict: any
# warning on stderr fails the suite.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
ASTER_BIN=${ASTER_BIN:-$ROOT/aster}
RUNNER=${RUNNER:-$ROOT/tests/run-aarch64.sh}
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT HUP INT TERM

strict_build() {
    # $1 = output label, rest = aster command (stdout kept, stderr checked).
    label=$1
    shift
    "$@" > "$TMP/$label.out" 2> "$TMP/$label.err" || {
        echo "FAIL: $label build exited non-zero" >&2
        cat "$TMP/$label.err" >&2
        exit 1
    }
    if grep -q "warning" "$TMP/$label.err"; then
        echo "FAIL: $label built with warnings" >&2
        cat "$TMP/$label.err" >&2
        exit 1
    fi
    if grep -q "error" "$TMP/$label.err"; then
        echo "FAIL: $label failed to build" >&2
        cat "$TMP/$label.err" >&2
        exit 1
    fi
}

strict_build std "$ASTER_BIN" build-obj "$ROOT/stdlib/aster_std.ast" \
    -o "$TMP/aster_std.o"
strict_build json "$ASTER_BIN" build-cn-obj --language en \
    "$ROOT/stdlib/json.ast" -o "$TMP/json.o"

mkdir -p "$TMP/app"
cat > "$TMP/app/json-probe.ast" <<'SRC'
// aster:language=en
struct Json值 { 种: i32, 整数: i64, 小数: i64, 文本: ptr, 长度: i32, 子: ptr, 数: i32 }
struct Buf { data: ptr, count: i32, cap: i32 }
extern fn json_parse(src: ptr<u8>, len: i32, out: ptr) : i32;
extern fn json_write(val: ptr, buf: ptr<Buf>) : i32;
extern fn json_get(obj: ptr, key: ptr) : ptr;
extern fn json_at(arr: ptr, index: i32) : ptr;
extern fn buf_init(b: ptr<Buf>, cap: i32) : i32;
extern fn buf_putc(b: ptr<Buf>, c: i32) : i32;
extern fn strlen(s: ptr<u8>) : i32;
extern fn strcmp(a: ptr<u8>, b: ptr<u8>) : i32;
extern fn write_all(fd: i32, buf: ptr<u8>, n: i32) : i32;
extern fn itoa(v: i64, buf: ptr<u8>) : i32;

fn put(s: ptr<u8>) : i32 { return write_all(1, s, strlen(s)); }
fn putn(v: i32) : i32 {
    let tmp: u8[24];
    let n: i32 = itoa(i64(v), &tmp);
    return write_all(1, &tmp, n);
}
fn check(ok: bool, name: ptr<u8>) : i32 {
    if (ok == false) {
        put("FAIL ");
        put(name);
        put("\n");
        return 1;
    }
    return 0;
}
fn write_is(v: ptr<Json值>, want: ptr<u8>) : bool {
    let b: Buf;
    if (buf_init(&b, 512) != 0) { return false; }
    let n: i32 = json_write(ptr(v), &b);
    if (n != strlen(want)) { return false; }
    if (strcmp(ptr<u8>(b.data), want) != 0) { return false; }
    return true;
}
fn kind_is(v: ptr<Json值>, k: i32) : bool {
    if (v == 0) { return false; }
    if (v.种 != k) { return false; }
    return true;
}
fn getkey(o: ptr<Json值>, key: ptr<u8>) : ptr {
    return json_get(ptr(o), ptr(key));
}

fn main() : i32 {
    let fails: i32 = 0;
    let g: i32 = 0;
    let v: Json值;
    let w: Json值;
    let rc: i32 = 0;

    // --- round-trip: parse -> write -> parse, canonical form ---------------
    let s1: ptr<u8> = "{\"a\":1,\"b\":[true,false,null],\"c\":\"hi\"}";
    g = g + check(json_parse(s1, strlen(s1), ptr(&v)) == 0, "rt-parse");
    g = g + check(write_is(&v, s1), "rt-write-identical");
    g = g + check(json_parse(s1, strlen(s1), ptr(&w)) == 0, "rt-reparse");
    g = g + check(write_is(&w, s1), "rt-write-stable");
    let a: ptr<Json值> = ptr<Json值>(getkey(&v, "a"));
    g = g + check(kind_is(a, 2), "rt-a-kind");
    g = g + check(a != 0 && a.整数 == 1, "rt-a-val");
    let b: ptr<Json值> = ptr<Json值>(getkey(&v, "b"));
    g = g + check(kind_is(b, 5), "rt-b-kind");
    g = g + check(b != 0 && b.数 == 3, "rt-b-count");
    let at0: ptr<Json值> = ptr<Json值>(json_at(ptr(b), 0));
    let at1: ptr<Json值> = ptr<Json值>(json_at(ptr(b), 1));
    let at2: ptr<Json值> = ptr<Json值>(json_at(ptr(b), 2));
    g = g + check(kind_is(at0, 1) && at0.整数 == 1, "rt-at-true");
    g = g + check(kind_is(at1, 1) && at1.整数 == 0, "rt-at-false");
    g = g + check(kind_is(at2, 0), "rt-at-null");
    let c: ptr<Json值> = ptr<Json值>(getkey(&v, "c"));
    g = g + check(kind_is(c, 4), "rt-c-kind");
    g = g + check(c != 0 && c.长度 == 2, "rt-c-len");
    g = g + check(c != 0 && strcmp(ptr<u8>(c.文本), "hi") == 0, "rt-c-text");
    g = g + check(getkey(&v, "zz") == 0, "rt-get-missing");
    g = g + check(json_at(ptr(b), 3) == 0, "rt-at-oob-high");
    g = g + check(json_at(ptr(b), 0 - 1) == 0, "rt-at-oob-neg");
    g = g + check(getkey(b, "a") == 0, "rt-get-on-array");
    g = g + check(json_at(ptr(&v), 0) == 0, "rt-at-on-object");
    if (g == 0) { put("roundtrip {\"a\":1} OK\n"); }
    fails = fails + g;

    // --- nested objects, empty containers, whitespace ----------------------
    g = 0;
    let s2: ptr<u8> = "  { \"a\" : { \"b\" : [1, {\"c\": []}] }, \"d\" : {} }  ";
    g = g + check(json_parse(s2, strlen(s2), ptr(&v)) == 0, "nest-parse");
    g = g + check(write_is(&v, "{\"a\":{\"b\":[1,{\"c\":[]}]},\"d\":{}}"), "nest-write");
    let inner: ptr<Json值> = ptr<Json值>(getkey(&v, "a"));
    let arr: ptr<Json值> = ptr<Json值>(getkey(inner, "b"));
    let one: ptr<Json值> = ptr<Json值>(json_at(ptr(arr), 0));
    let obj2: ptr<Json值> = ptr<Json值>(json_at(ptr(arr), 1));
    let empty: ptr<Json值> = ptr<Json值>(getkey(obj2, "c"));
    g = g + check(kind_is(one, 2) && one.整数 == 1, "nest-deep-int");
    g = g + check(kind_is(empty, 5) && empty.数 == 0, "nest-empty-array");
    g = g + check(getkey(&v, "d") != 0, "nest-empty-object");
    g = g + check(write_is(&v, "{\"a\":{\"b\":[1,{\"c\":[]}]},\"d\":{}}"), "nest-write2");
    let se: ptr<u8> = "{}";
    g = g + check(json_parse(se, strlen(se), ptr(&v)) == 0, "empty-obj-parse");
    g = g + check(getkey(&v, "a") == 0, "empty-obj-get");
    let sa: ptr<u8> = "[]";
    g = g + check(json_parse(sa, strlen(sa), ptr(&v)) == 0, "empty-arr-parse");
    g = g + check(json_at(ptr(&v), 0) == 0, "empty-arr-at");
    if (g == 0) { put("nested objects OK\n"); }
    fails = fails + g;

    // --- Chinese keys and text ----------------------------------------------
    g = 0;
    let s3: ptr<u8> = "{\"键\":\"中文值\",\"名\":[\"甲\",\"乙\"]}";
    g = g + check(json_parse(s3, strlen(s3), ptr(&v)) == 0, "zh-parse");
    g = g + check(write_is(&v, s3), "zh-write-identical");
    let jv: ptr<Json值> = ptr<Json值>(getkey(&v, "键"));
    g = g + check(kind_is(jv, 4), "zh-val-kind");
    g = g + check(jv != 0 && jv.长度 == 9, "zh-val-len");
    g = g + check(jv != 0 && strcmp(ptr<u8>(jv.文本), "中文值") == 0, "zh-val-text");
    let names: ptr<Json值> = ptr<Json值>(getkey(&v, "名"));
    let first: ptr<Json值> = ptr<Json值>(json_at(ptr(names), 0));
    g = g + check(kind_is(first, 4) && first.长度 == 3, "zh-elem-len");
    g = g + check(first != 0 && strcmp(ptr<u8>(first.文本), "甲") == 0, "zh-elem-text");
    if (g == 0) { put("chinese roundtrip OK\n"); }
    fails = fails + g;

    // --- escapes and unicode -----------------------------------------------
    g = 0;
    let s4: ptr<u8> = "\"a\\\"b\\\\c\x2fd\\be\\ff\\ng\\rh\\ti\"";
    rc = json_parse(s4, strlen(s4), ptr(&v));
    g = g + check(rc == 0, "esc-parse");
    g = g + check(rc == 0 && kind_is(&v, 4) && v.长度 == 17, "esc-len");
    g = g + check(rc == 0 && load_u8(ptr<u8>(v.文本) + 1) == 34, "esc-quote-byte");
    g = g + check(rc == 0 && load_u8(ptr<u8>(v.文本) + 3) == 92, "esc-backslash-byte");
    g = g + check(rc == 0 && load_u8(ptr<u8>(v.文本) + 5) == 47, "esc-slash-byte");
    g = g + check(write_is(&v, "\"a\\\"b\\\\c/d\\be\\ff\\ng\\rh\\ti\""), "esc-write");
    let s5: ptr<u8> = "\"a\\u4e2d\\u6587\"";
    g = g + check(json_parse(s5, strlen(s5), ptr(&v)) == 0, "uni-parse");
    g = g + check(kind_is(&v, 4) && v.长度 == 7, "uni-len");
    g = g + check(write_is(&v, "\"a中文\""), "uni-write");
    let s6: ptr<u8> = "\"\\uD83D\\uDE00\"";
    rc = json_parse(s6, strlen(s6), ptr(&v));
    g = g + check(rc == 0, "surr-parse");
    g = g + check(rc == 0 && kind_is(&v, 4) && v.长度 == 4, "surr-len");
    g = g + check(rc == 0 && load_u8(ptr<u8>(v.文本)) == 240, "surr-first-byte");
    let wb: Buf;
    buf_init(&wb, 64);
    g = g + check(json_write(ptr(&v), &wb) == 6, "surr-write-len");
    g = g + check(load_u8(ptr<u8>(wb.data) + 1) == 240, "surr-write-byte");
    g = g + check(load_u8(ptr<u8>(wb.data) + 4) == 128, "surr-write-last");
    if (g == 0) { put("escapes and unicode OK\n"); }
    fails = fails + g;

    // --- integers and fixed-point fractions ---------------------------------
    g = 0;
    let n1: ptr<u8> = "42";
    g = g + check(json_parse(n1, strlen(n1), ptr(&v)) == 0 && kind_is(&v, 2) && v.整数 == 42, "num-42");
    let n2: ptr<u8> = "-17";
    g = g + check(json_parse(n2, strlen(n2), ptr(&v)) == 0 && v.整数 == 0 - 17, "num-neg");
    let n3: ptr<u8> = "-9223372036854775808";
    g = g + check(json_parse(n3, strlen(n3), ptr(&v)) == 0 && v.整数 == 0 - 9223372036854775807 - 1, "num-i64min");
    g = g + check(write_is(&v, n3), "num-i64min-write");
    let n4: ptr<u8> = "9223372036854775807";
    g = g + check(json_parse(n4, strlen(n4), ptr(&v)) == 0 && v.整数 == 9223372036854775807, "num-i64max");
    g = g + check(write_is(&v, n4), "num-i64max-write");
    let n5: ptr<u8> = "1.5";
    g = g + check(json_parse(n5, strlen(n5), ptr(&v)) == 0 && kind_is(&v, 3) && v.小数 == 98304, "num-1.5");
    let n6: ptr<u8> = "-2.25";
    g = g + check(json_parse(n6, strlen(n6), ptr(&v)) == 0 && v.小数 == 0 - 147456, "num-neg-frac");
    let n7: ptr<u8> = "0.1";
    g = g + check(json_parse(n7, strlen(n7), ptr(&v)) == 0 && v.小数 == 6554, "num-0.1");
    let n8: ptr<u8> = "1e2";
    g = g + check(json_parse(n8, strlen(n8), ptr(&v)) == 0 && v.小数 == 6553600, "num-1e2");
    g = g + check(write_is(&v, "100.0"), "num-1e2-write");
    g = g + check(json_parse("100.0", 5, ptr(&w)) == 0 && write_is(&w, "100.0"), "num-1e2-stable");
    let n9: ptr<u8> = "1.5e-1";
    g = g + check(json_parse(n9, strlen(n9), ptr(&v)) == 0 && v.小数 == 9830, "num-exp-neg");
    let n10: ptr<u8> = "2.50";
    g = g + check(json_parse(n10, strlen(n10), ptr(&v)) == 0 && v.小数 == 163840, "num-2.50");
    g = g + check(write_is(&v, "2.5"), "num-2.50-write");
    let n11: ptr<u8> = "0.000001";
    g = g + check(json_parse(n11, strlen(n11), ptr(&v)) == 0 && v.小数 == 0, "num-tiny");
    g = g + check(write_is(&v, "0.0"), "num-tiny-write");
    let n12: ptr<u8> = "3.14159";
    g = g + check(json_parse(n12, strlen(n12), ptr(&v)) == 0 && v.小数 == 205887, "num-pi");
    g = g + check(write_is(&v, "3.141586"), "num-pi-write");
    g = g + check(json_parse("3.141586", 8, ptr(&w)) == 0 && w.小数 == 205887, "num-pi-roundtrip");
    let n13: ptr<u8> = "1e-3";
    g = g + check(json_parse(n13, strlen(n13), ptr(&v)) == 0 && v.小数 == 66, "num-1e-3");
    let n14: ptr<u8> = "-0.5";
    g = g + check(json_parse(n14, strlen(n14), ptr(&v)) == 0 && v.小数 == 0 - 32768, "num-neg-half");
    g = g + check(write_is(&v, "-0.5"), "num-neg-half-write");
    let n15: ptr<u8> = "0.5e1";
    g = g + check(json_parse(n15, strlen(n15), ptr(&v)) == 0 && v.小数 == 327680, "num-half-exp");
    let n16: ptr<u8> = "1.0000000001";
    g = g + check(json_parse(n16, strlen(n16), ptr(&v)) == 0 && v.小数 == 65536, "num-9digits");
    g = g + check(write_is(&v, "1.0"), "num-9digits-write");
    let n17: ptr<u8> = "[1,2.00,1e2]";
    g = g + check(json_parse(n17, strlen(n17), ptr(&v)) == 0, "num-mixed-parse");
    g = g + check(write_is(&v, "[1,2.0,100.0]"), "num-mixed-write");
    let n18: ptr<u8> = "true";
    g = g + check(json_parse(n18, strlen(n18), ptr(&v)) == 0 && kind_is(&v, 1) && v.整数 == 1, "num-true");
    let n19: ptr<u8> = "null";
    g = g + check(json_parse(n19, strlen(n19), ptr(&v)) == 0 && kind_is(&v, 0), "num-null");
    g = g + check(write_is(&v, "null"), "num-null-write");
    if (g == 0) { put("numbers OK\n"); }
    fails = fails + g;

    // --- error sentinels: -(offset + 1) --------------------------------------
    g = 0;
    let e0: ptr<u8> = "";
    g = g + check(json_parse(e0, 0, ptr(&v)) == 0 - 1, "err-empty");
    let e1: ptr<u8> = "   ";
    g = g + check(json_parse(e1, strlen(e1), ptr(&v)) == 0 - 4, "err-blank");
    let e2: ptr<u8> = "{";
    g = g + check(json_parse(e2, strlen(e2), ptr(&v)) == 0 - 2, "err-open-brace");
    let e3: ptr<u8> = "{\"a\":}";
    g = g + check(json_parse(e3, strlen(e3), ptr(&v)) == 0 - 6, "err-missing-value");
    let e4: ptr<u8> = "{\"a\":1,}";
    g = g + check(json_parse(e4, strlen(e4), ptr(&v)) == 0 - 8, "err-trailing-comma-obj");
    let e5: ptr<u8> = "{\"a\":1,\"a\":2}";
    g = g + check(json_parse(e5, strlen(e5), ptr(&v)) == 0 - 8, "err-dup-key");
    let e6: ptr<u8> = "01";
    g = g + check(json_parse(e6, strlen(e6), ptr(&v)) == 0 - 2, "err-leading-zero");
    let e7: ptr<u8> = ".5";
    g = g + check(json_parse(e7, strlen(e7), ptr(&v)) == 0 - 1, "err-leading-dot");
    let e8: ptr<u8> = "1e";
    g = g + check(json_parse(e8, strlen(e8), ptr(&v)) == 0 - 3, "err-bare-exp");
    let e9: ptr<u8> = "tru";
    g = g + check(json_parse(e9, strlen(e9), ptr(&v)) == 0 - 4, "err-short-true");
    let e10: ptr<u8> = "nul";
    g = g + check(json_parse(e10, strlen(e10), ptr(&v)) == 0 - 4, "err-short-null");
    let e11: ptr<u8> = "[1,2";
    g = g + check(json_parse(e11, strlen(e11), ptr(&v)) == 0 - 5, "err-open-array");
    let e12: ptr<u8> = "[1 2]";
    g = g + check(json_parse(e12, strlen(e12), ptr(&v)) == 0 - 4, "err-missing-comma");
    let e13: ptr<u8> = "{\"a\" 1}";
    g = g + check(json_parse(e13, strlen(e13), ptr(&v)) == 0 - 6, "err-missing-colon");
    let e14: ptr<u8> = "\"abc";
    g = g + check(json_parse(e14, strlen(e14), ptr(&v)) == 0 - 5, "err-unterminated");
    let e15: ptr<u8> = "\"a\\x\"";
    g = g + check(json_parse(e15, strlen(e15), ptr(&v)) == 0 - 3, "err-bad-escape");
    let e16: ptr<u8> = "\"a\\uD83D\"";
    g = g + check(json_parse(e16, strlen(e16), ptr(&v)) == 0 - 3, "err-lone-high");
    let e17: ptr<u8> = "\"a\\uD83D\\u0041\"";
    g = g + check(json_parse(e17, strlen(e17), ptr(&v)) == 0 - 3, "err-bad-low");
    let e18: ptr<u8> = "\"a\\uDC00\"";
    g = g + check(json_parse(e18, strlen(e18), ptr(&v)) == 0 - 3, "err-lone-low");
    let e19: ptr<u8> = "[1,]";
    g = g + check(json_parse(e19, strlen(e19), ptr(&v)) == 0 - 4, "err-trailing-comma-arr");
    let e20: ptr<u8> = "1 2";
    g = g + check(json_parse(e20, strlen(e20), ptr(&v)) == 0 - 3, "err-trailing-garbage");
    let e21: ptr<u8> = "9223372036854775808";
    g = g + check(json_parse(e21, strlen(e21), ptr(&v)) == 0 - 1, "err-int-overflow");
    let e22: ptr<u8> = "1e999";
    g = g + check(json_parse(e22, strlen(e22), ptr(&v)) == 0 - 1, "err-exp-overflow");
    let e23: ptr<u8> = "-9223372036854775809";
    g = g + check(json_parse(e23, strlen(e23), ptr(&v)) == 0 - 1, "err-neg-overflow");
    let e24: ptr<u8> = "{\"a\":01}";
    g = g + check(json_parse(e24, strlen(e24), ptr(&v)) == 0 - 7, "err-zero-in-obj");
    let e25: ptr<u8> = "1.5e999";
    g = g + check(json_parse(e25, strlen(e25), ptr(&v)) == 0 - 1, "err-frac-exp-overflow");
    if (g == 0) { put("error sentinel -8 dup key OK\n"); }
    fails = fails + g;

    // --- raw bytes: invalid UTF-8, control char, truncated sequence ---------
    g = 0;
    let r1: u8[3];
    r1[0] = 34;
    r1[1] = 255;
    r1[2] = 34;
    g = g + check(json_parse(&r1, 3, ptr(&v)) == 0 - 2, "raw-bad-utf8");
    let r2: u8[5];
    r2[0] = 34;
    r2[1] = 97;
    r2[2] = 1;
    r2[3] = 98;
    r2[4] = 34;
    g = g + check(json_parse(&r2, 5, ptr(&v)) == 0 - 3, "raw-control-char");
    let r3: u8[4];
    r3[0] = 34;
    r3[1] = 228;
    r3[2] = 184;
    r3[3] = 34;
    g = g + check(json_parse(&r3, 4, ptr(&v)) == 0 - 2, "raw-truncated-utf8");
    if (g == 0) { put("raw bytes OK\n"); }
    fails = fails + g;

    // --- nesting depth: 64 ok, 65 errors at offset 64 -----------------------
    g = 0;
    let db: Buf;
    buf_init(&db, 256);
    let k: i32 = 0;
    while (k < 64) { buf_putc(&db, 91); k = k + 1; }
    buf_putc(&db, 49);
    k = 0;
    while (k < 64) { buf_putc(&db, 93); k = k + 1; }
    rc = json_parse(ptr<u8>(db.data), db.count, ptr(&v));
    g = g + check(rc == 0, "depth-64-parse");
    g = g + check(write_is(&v, ptr<u8>(db.data)), "depth-64-write");
    let db2: Buf;
    buf_init(&db2, 256);
    k = 0;
    while (k < 65) { buf_putc(&db2, 91); k = k + 1; }
    buf_putc(&db2, 49);
    k = 0;
    while (k < 65) { buf_putc(&db2, 93); k = k + 1; }
    rc = json_parse(ptr<u8>(db2.data), db2.count, ptr(&v));
    g = g + check(rc == 0 - 65, "depth-65-error");
    if (g == 0) { put("nesting depth OK\n"); }
    fails = fails + g;

    // --- buffer-full contract and bad arguments -----------------------------
    g = 0;
    let nb: ptr<u8> = "42";
    g = g + check(json_parse(nb, strlen(nb), ptr(&v)) == 0, "buf-parse");
    let raw: u8[4];
    let sm: Buf;
    sm.data = ptr(&raw);
    sm.count = 0;
    sm.cap = 4;
    g = g + check(json_write(ptr(&v), &sm) == 2, "buf-exact-fit");
    g = g + check(strcmp(ptr<u8>(sm.data), "42") == 0, "buf-exact-text");
    sm.count = 0;
    sm.cap = 2;
    g = g + check(json_write(ptr(&v), &sm) == 0 - 1, "buf-full");
    let nb2: ptr<u8> = "123456789";
    g = g + check(json_parse(nb2, strlen(nb2), ptr(&v)) == 0, "buf-parse9");
    sm.count = 0;
    sm.cap = 4;
    g = g + check(json_write(ptr(&v), &sm) == 0 - 1, "buf-full9");
    g = g + check(json_write(0, &sm) == 0 - 1, "buf-null-val");
    let wb2: Buf;
    buf_init(&wb2, 16);
    g = g + check(json_write(ptr(&v), 0) == 0 - 1, "buf-null-buf");
    g = g + check(json_parse(0, 3, ptr(&v)) == 0 - 1, "arg-null-src");
    g = g + check(json_parse(nb, 0 - 1, ptr(&v)) == 0 - 1, "arg-neg-len");
    g = g + check(json_parse(nb, strlen(nb), 0) == 0 - 1, "arg-null-out");
    if (g == 0) { put("buffer contract OK\n"); }
    fails = fails + g;

    put("json checks: ");
    putn(fails);
    put(" failures\n");
    return fails;
}
SRC

strict_build probe "$ASTER_BIN" build-cn-obj --language en \
    "$TMP/app/json-probe.ast" -o "$TMP/json-probe.o"
"$ASTER_BIN" link-obj "$TMP/json-probe.o" "$TMP/json.o" "$TMP/aster_std.o" \
    -o "$TMP/json-probe" > "$TMP/link.out" 2> "$TMP/link.err"
if [ -s "$TMP/link.err" ]; then
    echo "FAIL: link failed" >&2
    cat "$TMP/link.err" >&2
    exit 1
fi

if "$RUNNER" "$TMP/json-probe" > "$TMP/run.out" 2> "$TMP/run.err"; then status=0; else status=$?; fi
cat "$TMP/run.out"
if [ "$status" -ne 0 ]; then
    echo "FAIL: json probe exited $status" >&2
    cat "$TMP/run.err" >&2
    exit 1
fi
grep -q 'roundtrip {"a":1} OK' "$TMP/run.out" || { echo "FAIL: missing roundtrip evidence" >&2; exit 1; }
grep -q 'chinese roundtrip OK' "$TMP/run.out" || { echo "FAIL: missing chinese evidence" >&2; exit 1; }
grep -q 'error sentinel -8 dup key OK' "$TMP/run.out" || { echo "FAIL: missing error evidence" >&2; exit 1; }
grep -q 'json checks: 0 failures' "$TMP/run.out" || { echo "FAIL: probe reported failures" >&2; exit 1; }

echo 'PASS: JSON standard library group (cn-json-checks)'
