#!/bin/sh
# tests/cn/cn-kv-checks.sh — §4.17 database segment 1: pure Aster KV store.
#
# The KV implementation lives in stdlib/aster_std.ast (§4.17, merged at
# integration) and calls §4.16 json_parse, which lives in stdlib/json.ast:
# the probes declare the routines they use and link std.o + json.o.
#
# Layers:
#   [1] strictly build the compiler (or reuse $ASTER_BIN when set)
#   [2] the objects: std.o (128 functions, KV inside) + json.o
#   [3] the main probe: bad path, put/get/del, Chinese round trip,
#       overwrite, limits, double close, in-process reopen, fill to 256
#   [4] cross-process persistence: a writer process, then a reader
#   [5] torn-tail recovery: garbage appended to the file, then reopen
#   [6] bad magic: a foreign file is refused with -1
#   [7] the file on disk: magic line present, Chinese bytes stored raw
#   [8] mutation: a KV that accepts invalid JSON must be caught
set -eu
cd "$(dirname "$0")/../.."
RUNNER=${RUNNER:-tests/run-aarch64.sh}
case "$RUNNER" in
    /*) ;;
    *) if [ -f "$RUNNER" ]; then RUNNER="$(cd "$(dirname "$RUNNER")" && pwd)/$(basename "$RUNNER")"; fi ;;
esac
. tests/lib/tmpdir.sh
CXX=${CXX:-c++}
WORK=$(mktemp -d "$TMPD/kv-checks.XXXXXX")
trap 'rm -rf "$WORK"' EXIT HUP INT TERM
OUT="$WORK/out"
mkdir -p "$OUT" "$OUT/run"
fail(){ echo "FAIL: $*" >&2; exit 1; }
ok(){ printf '  %-46s %s\n' "$1" 'ok'; }

if [ -n "${ASTER_BIN:-}" ]; then
    ASTER="$ASTER_BIN"
else
    ASTER="$WORK/kv-aster"
    printf '%s\n' '[1/8] Strictly build Aster compiler'
    $CXX -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -o "$ASTER" src/aster.cpp
    ok 'compiler built'
fi

printf '%s\n' '[2/8] the objects'
"$ASTER" build-obj stdlib/aster_std.ast -o "$OUT/std.o" >"$OUT/std.log" 2>&1 \
    || fail "the library did not build: $(tail -3 "$OUT/std.log")"
grep -q '128 functions, 57 globals' "$OUT/std.log" || fail "the library's shape changed: $(tail -1 "$OUT/std.log")"
"$ASTER" build-cn-obj --language en stdlib/json.ast -o "$OUT/json.o" >"$OUT/json.log" 2>&1 \
    || fail "the JSON file did not build: $(tail -3 "$OUT/json.log")"
grep -q '23 functions' "$OUT/json.log" || fail "the JSON shape changed: $(tail -1 "$OUT/json.log")"
ok 'std.o (128 functions, KV inside) + json.o (23 functions)'

# Shared probe prologue: externs + tiny print helpers.
PROLOGUE='extern fn db_open(path: ptr<u8>) : i32;
extern fn db_close(db: i32) : i32;
extern fn db_put(db: i32, key: ptr<u8>, val: ptr<u8>) : i32;
extern fn db_get(db: i32, key: ptr<u8>, out: ptr<u8>, cap: i32) : i32;
extern fn db_del(db: i32, key: ptr<u8>) : i32;
extern fn db_error(db: i32) : ptr;
extern fn write_all(fd: i32, buf: ptr<u8>, n: i32) : i32;
extern fn strlen(s: ptr<u8>) : i32;
extern fn strcmp(a: ptr<u8>, b: ptr<u8>) : i32;
extern fn fmt_i32(buf: ptr<u8>, v: i32) : i32;
fn putstr(s: ptr<u8>) : i32 { return write_all(1, s, strlen(s)); }
fn puti32(v: i32) : i32 {
    let b: u8[16] = 0;
    let n: i32 = fmt_i32(&b, v);
    return write_all(1, &b, n);
}
fn puterr(db: i32) : i32 {
    let e: ptr = db_error(db);
    if (e == 0) { return putstr("0"); }
    return putstr(e);
}
let fails: i32 = 0;
fn check(c: bool, name: ptr<u8>) : i32 {
    if (c) {
        return 1;
    }
    fails = fails + 1;
    putstr("FAIL ");
    putstr(name);
    putstr("\n");
    return 0;
}
'

printf '%s\n' '[3/8] the main probe'
{ printf '%s\n' "$PROLOGUE"; cat <<'SRC'
fn main() : i32 {
    let h0: i32 = db_open("no-such-dir/kv.db");
    putstr("OPEN_BAD_PATH ");
    puti32(h0);
    putstr("\n");
    check(h0 == 0 - 1, "open-bad-path");
    let db: i32 = db_open("kv-main.db");
    putstr("OPEN_OK ");
    puti32(db);
    putstr("\n");
    check(db >= 0, "open-ok");
    let h2: i32 = db_open("kv-main.db");
    putstr("OPEN_TWICE ");
    puti32(h2);
    putstr("\n");
    check(h2 == 0 - 1, "open-twice");
    let hs: i32[8] = 0;
    let opened: i32 = 0;
    let i2: i32 = 0;
    while (i2 < 8) {
        let pb: u8[16] = 0;
        store_u8(&pb + 0, 115);
        store_u8(&pb + 1, 108);
        store_u8(&pb + 2, 111);
        store_u8(&pb + 3, 116);
        let d: i32 = fmt_i32(&pb + 4, i2);
        store_u8(&pb + 4 + d, 46);
        store_u8(&pb + 5 + d, 100);
        store_u8(&pb + 6 + d, 98);
        store_u8(&pb + 7 + d, 0);
        hs[i2] = db_open(&pb);
        if (hs[i2] >= 0) { opened = opened + 1; }
        i2 = i2 + 1;
    }
    putstr("OPEN_SLOTS ");
    puti32(opened);
    putstr("\n");
    check(opened == 7, "open-7-more-slots");
    let h9: i32 = db_open("slot9.db");
    putstr("OPEN_NINTH ");
    puti32(h9);
    putstr("\n");
    check(h9 == 0 - 1, "open-ninth");
    i2 = 0;
    while (i2 < 8) {
        if (hs[i2] >= 0) {
            let c: i32 = db_close(hs[i2]);
            check(c == 0, "close-slot");
        }
        i2 = i2 + 1;
    }
    let r: i32 = db_put(db, "bad", "not json");
    putstr("PUT_BAD_JSON ");
    puti32(r);
    putstr(" ");
    puterr(db);
    putstr("\n");
    check(r == 0 - 1, "put-bad-json");
    r = db_put(db, "bad2", "1 2");
    check(r == 0 - 1, "put-trailing-garbage");
    r = db_put(db, "name", "\"aster\"");
    check(r == 0, "put-name");
    let buf: u8[512] = 0;
    r = db_get(db, "name", &buf, 512);
    putstr("GET name ");
    puti32(r);
    putstr(" ");
    putstr(&buf);
    putstr("\n");
    check(r == 7, "get-name-len");
    check(strcmp(&buf, "\"aster\"") == 0, "get-name-val");
    r = db_put(db, "a b", "true");
    check(r == 0, "put-space-key");
    r = db_get(db, "a b", &buf, 512);
    check(r == 4, "get-space-key-len");
    check(strcmp(&buf, "true") == 0, "get-space-key-val");
    r = db_put(db, "名字", "\"你好\"");
    check(r == 0, "put-cn");
    r = db_get(db, "名字", &buf, 512);
    putstr("GET_CN ");
    puti32(r);
    putstr(" ");
    putstr(&buf);
    putstr("\n");
    check(r == 8, "get-cn-len");
    check(strcmp(&buf, "\"你好\"") == 0, "get-cn-val");
    r = db_put(db, "name", "42");
    check(r == 0, "put-overwrite");
    r = db_get(db, "name", &buf, 512);
    check(r == 2, "get-overwrite-len");
    check(strcmp(&buf, "42") == 0, "get-overwrite-val");
    r = db_get(db, "nope", &buf, 512);
    putstr("GET_MISSING ");
    puti32(r);
    putstr(" ");
    puterr(db);
    putstr("\n");
    check(r == 0 - 1, "get-missing");
    r = db_del(db, "nope");
    putstr("DEL_MISSING ");
    puti32(r);
    putstr("\n");
    check(r == 0, "del-missing");
    r = db_del(db, "a b");
    check(r == 1, "del-ok");
    r = db_get(db, "a b", &buf, 512);
    check(r == 0 - 1, "get-after-del");
    r = db_get(db, "名字", &buf, 3);
    putstr("GET_SMALL_BUF ");
    puti32(r);
    putstr(" ");
    puterr(db);
    putstr("\n");
    check(r == 0 - 1, "get-small-buf");
    r = db_put(db, "", "1");
    check(r == 0 - 1, "put-empty-key");
    let big: u8[5000] = 0;
    let bigout: u8[5000] = 0;
    let i: i32 = 0;
    while (i < 256) {
        store_u8(&big + i, 107);
        i = i + 1;
    }
    store_u8(&big + 256, 0);
    r = db_put(db, &big, "1");
    putstr("PUT_LONG_KEY ");
    puti32(r);
    putstr(" ");
    puterr(db);
    putstr("\n");
    check(r == 0 - 1, "put-long-key");
    store_u8(&big + 255, 0);
    r = db_put(db, &big, "1");
    check(r == 0, "put-255-key");
    r = db_del(db, &big);
    check(r == 1, "del-255-key");
    i = 0;
    while (i < 4097) {
        store_u8(&big + i, 120);
        i = i + 1;
    }
    store_u8(&big + 4097, 0);
    r = db_put(db, "big", &big);
    putstr("PUT_LONG_VAL ");
    puti32(r);
    putstr(" ");
    puterr(db);
    putstr("\n");
    check(r == 0 - 1, "put-long-val");
    store_u8(&big + 0, 34);
    i = 1;
    while (i < 4095) {
        store_u8(&big + i, 120);
        i = i + 1;
    }
    store_u8(&big + 4095, 34);
    store_u8(&big + 4096, 0);
    r = db_put(db, "big", &big);
    check(r == 0, "put-4096-val");
    r = db_get(db, "big", &buf, 512);
    check(r == 0 - 1, "get-4096-small-buf");
    r = db_get(db, "big", &bigout, 5000);
    check(r == 4096, "get-4096-len");
    check(load_u8(&bigout + 0) == 34, "get-4096-first");
    check(load_u8(&bigout + 4095) == 34, "get-4096-last");
    r = db_put(db, "ok", "null");
    check(r == 0, "put-null");
    check(db_error(db) == 0, "err-cleared");
    putstr("ERR_CLEAR ");
    if (db_error(db) == 0) { putstr("0\n"); } else { putstr("SET\n"); }
    r = db_close(db);
    check(r == 0, "close-ok");
    r = db_close(db);
    putstr("CLOSE_TWICE ");
    puti32(r);
    putstr("\n");
    check(r == 0 - 1, "close-twice");
    check(db_error(db) == 0, "err-dead-handle");
    db = db_open("kv-main.db");
    check(db >= 0, "reopen-ok");
    r = db_get(db, "名字", &buf, 512);
    putstr("REOPEN_GET_CN ");
    puti32(r);
    putstr(" ");
    putstr(&buf);
    putstr("\n");
    check(r == 8, "reopen-cn-len");
    check(strcmp(&buf, "\"你好\"") == 0, "reopen-cn-val");
    r = db_get(db, "name", &buf, 512);
    check(r == 2, "reopen-overwrite-len");
    check(strcmp(&buf, "42") == 0, "reopen-overwrite-val");
    r = db_get(db, "a b", &buf, 512);
    check(r == 0 - 1, "reopen-del-stays-deleted");
    r = db_get(db, "big", &bigout, 5000);
    check(r == 4096, "reopen-big");
    i = 0;
    let n: i32 = 0;
    while (i < 300) {
        let kb: u8[16] = 0;
        store_u8(&kb, 107);
        let d: i32 = fmt_i32(&kb + 1, i);
        store_u8(&kb + 1 + d, 0);
        r = db_put(db, &kb, "0");
        if (r == 0) { n = n + 1; }
        i = i + 1;
    }
    putstr("FILL_ADDED ");
    puti32(n);
    putstr("\n");
    check(n == 252, "fill-to-256");
    r = db_put(db, "one-more", "0");
    putstr("PUT_FULL ");
    puti32(r);
    putstr(" ");
    puterr(db);
    putstr("\n");
    check(r == 0 - 1, "put-when-full");
    r = db_close(db);
    check(r == 0, "close-final");
    if (fails == 0) { putstr("MAIN_PROBE_PASS\n"); }
    return fails;
}
SRC
} > "$OUT/main.ast"
"$ASTER" build-obj "$OUT/main.ast" -o "$OUT/main.o" >"$OUT/main.log" 2>&1 \
    || fail "the main probe did not compile: $(tail -3 "$OUT/main.log")"
"$ASTER" link-obj "$OUT/main.o" "$OUT/std.o" "$OUT/json.o" \
    -o "$OUT/main" >"$OUT/link.log" 2>&1 \
    || fail "the main probe did not link: $(tail -2 "$OUT/link.log")"
(cd "$OUT/run" && "$RUNNER" "$OUT/main" >"$OUT/main.out" 2>"$OUT/main.err") \
    || fail "the main probe exited non-zero: $(cat "$OUT/main.out" "$OUT/main.err" | tail -5)"
for want in 'OPEN_BAD_PATH -1' 'OPEN_OK 0' 'OPEN_TWICE -1' 'OPEN_SLOTS 7' 'OPEN_NINTH -1' \
    'PUT_BAD_JSON -1 value is not valid JSON' \
    'GET name 7 "aster"' 'GET_CN 8 "你好"' 'GET_MISSING -1 key not found' \
    'DEL_MISSING 0' 'GET_SMALL_BUF -1 buffer too small' \
    'PUT_LONG_KEY -1 key too long' 'PUT_LONG_VAL -1 value too long' \
    'PUT_FULL -1 database full' 'CLOSE_TWICE -1' 'ERR_CLEAR 0' \
    'REOPEN_GET_CN 8 "你好"' 'FILL_ADDED 252' 'MAIN_PROBE_PASS'; do
    grep -qF "$want" "$OUT/main.out" || fail "missing line in main probe output: $want (got: $(tail -20 "$OUT/main.out"))"
done
ok 'main probe: 50 check sites, persistence + Chinese + limits'

printf '%s\n' '[4/8] cross-process persistence'
{ printf '%s\n' "$PROLOGUE"; cat <<'SRC'
fn main() : i32 {
    let db: i32 = db_open("kv-persist.db");
    check(db >= 0, "write-open");
    let r: i32 = db_put(db, "持久", "\"你好世界\"");
    check(r == 0, "write-put-cn");
    r = db_put(db, "n", "7");
    check(r == 0, "write-put-n");
    r = db_close(db);
    check(r == 0, "write-close");
    if (fails == 0) { putstr("WRITE_DONE\n"); }
    return fails;
}
SRC
} > "$OUT/write.ast"
{ printf '%s\n' "$PROLOGUE"; cat <<'SRC'
fn main() : i32 {
    let db: i32 = db_open("kv-persist.db");
    check(db >= 0, "read-open");
    let buf: u8[512] = 0;
    let r: i32 = db_get(db, "持久", &buf, 512);
    putstr("READ_CN ");
    puti32(r);
    putstr(" ");
    putstr(&buf);
    putstr("\n");
    check(r == 14, "read-cn-len");
    check(strcmp(&buf, "\"你好世界\"") == 0, "read-cn-val");
    r = db_get(db, "n", &buf, 512);
    putstr("READ_N ");
    puti32(r);
    putstr(" ");
    putstr(&buf);
    putstr("\n");
    check(r == 1, "read-n-len");
    check(strcmp(&buf, "7") == 0, "read-n-val");
    r = db_close(db);
    check(r == 0, "read-close");
    if (fails == 0) { putstr("READ_PROBE_PASS\n"); }
    return fails;
}
SRC
} > "$OUT/read.ast"
for p in write read; do
    "$ASTER" build-obj "$OUT/$p.ast" -o "$OUT/$p.o" >"$OUT/$p.log" 2>&1 \
        || fail "the $p probe did not compile: $(tail -3 "$OUT/$p.log")"
    "$ASTER" link-obj "$OUT/$p.o" "$OUT/std.o" "$OUT/json.o" \
        -o "$OUT/$p" >"$OUT/$p-link.log" 2>&1 \
        || fail "the $p probe did not link: $(tail -2 "$OUT/$p-link.log")"
done
(cd "$OUT/run" && "$RUNNER" "$OUT/write" >"$OUT/write.out" 2>&1) \
    || fail "the write probe exited non-zero: $(cat "$OUT/write.out" | tail -5)"
grep -qF 'WRITE_DONE' "$OUT/write.out" || fail "the write probe did not finish"
(cd "$OUT/run" && "$RUNNER" "$OUT/read" >"$OUT/read.out" 2>&1) \
    || fail "the read probe exited non-zero: $(cat "$OUT/read.out" | tail -5)"
for want in 'READ_CN 14 "你好世界"' 'READ_N 1 7' 'READ_PROBE_PASS'; do
    grep -qF "$want" "$OUT/read.out" || fail "missing line in read probe output: $want"
done
ok 'cross-process persistence: writer + reader agree'

printf '%s\n' '[5/8] torn-tail recovery'
printf 'GARBAGE-NO-NEWLINE' >> "$OUT/run/kv-persist.db"
{ printf '%s\n' "$PROLOGUE"; cat <<'SRC'
fn main() : i32 {
    let db: i32 = db_open("kv-persist.db");
    check(db >= 0, "recover-open");
    putstr("RECOVER_ERR ");
    puterr(db);
    putstr("\n");
    let buf: u8[512] = 0;
    let r: i32 = db_get(db, "持久", &buf, 512);
    putstr("RECOVER_GET ");
    puti32(r);
    putstr(" ");
    putstr(&buf);
    putstr("\n");
    check(r == 14, "recover-len");
    check(strcmp(&buf, "\"你好世界\"") == 0, "recover-val");
    r = db_put(db, "after", "\"recovered\"");
    check(r == 0, "recover-put-after");
    r = db_close(db);
    check(r == 0, "recover-close");
    if (fails == 0) { putstr("RECOVER_PROBE_PASS\n"); }
    return fails;
}
SRC
} > "$OUT/recover.ast"
"$ASTER" build-obj "$OUT/recover.ast" -o "$OUT/recover.o" >"$OUT/recover.log" 2>&1 \
    || fail "the recover probe did not compile: $(tail -3 "$OUT/recover.log")"
"$ASTER" link-obj "$OUT/recover.o" "$OUT/std.o" "$OUT/json.o" \
    -o "$OUT/recover" >"$OUT/recover-link.log" 2>&1 \
    || fail "the recover probe did not link: $(tail -2 "$OUT/recover-link.log")"
(cd "$OUT/run" && "$RUNNER" "$OUT/recover" >"$OUT/recover.out" 2>&1) \
    || fail "the recover probe exited non-zero: $(cat "$OUT/recover.out" | tail -5)"
for want in 'RECOVER_ERR recovered truncated tail record' 'RECOVER_GET 14 "你好世界"' 'RECOVER_PROBE_PASS'; do
    grep -qF "$want" "$OUT/recover.out" || fail "missing line in recover probe output: $want"
done
ok 'torn tail recovered, earlier records intact'

printf '%s\n' '[6/8] bad magic refused'
printf 'NOPE\n' > "$OUT/run/kv-bad.db"
{ printf '%s\n' "$PROLOGUE"; cat <<'SRC'
fn main() : i32 {
    let db: i32 = db_open("kv-bad.db");
    putstr("OPEN_BAD_MAGIC ");
    puti32(db);
    putstr("\n");
    check(db == 0 - 1, "open-bad-magic");
    if (fails == 0) { putstr("BADMAGIC_PROBE_PASS\n"); }
    return fails;
}
SRC
} > "$OUT/badmagic.ast"
"$ASTER" build-obj "$OUT/badmagic.ast" -o "$OUT/badmagic.o" >"$OUT/badmagic.log" 2>&1 \
    || fail "the bad-magic probe did not compile: $(tail -3 "$OUT/badmagic.log")"
"$ASTER" link-obj "$OUT/badmagic.o" "$OUT/std.o" "$OUT/json.o" \
    -o "$OUT/badmagic" >"$OUT/badmagic-link.log" 2>&1 \
    || fail "the bad-magic probe did not link: $(tail -2 "$OUT/badmagic-link.log")"
(cd "$OUT/run" && "$RUNNER" "$OUT/badmagic" >"$OUT/badmagic.out" 2>&1) \
    || fail "the bad-magic probe exited non-zero: $(cat "$OUT/badmagic.out" | tail -5)"
for want in 'OPEN_BAD_MAGIC -1' 'BADMAGIC_PROBE_PASS'; do
    grep -qF "$want" "$OUT/badmagic.out" || fail "missing line in bad-magic probe output: $want"
done
ok 'foreign file refused with -1'

printf '%s\n' '[7/8] the file on disk'
printf 'ASTERKV1\n' > "$OUT/want.magic"
head -c 9 "$OUT/run/kv-main.db" > "$OUT/got.magic" || fail "cannot read kv-main.db"
cmp -s "$OUT/want.magic" "$OUT/got.magic" || fail "kv-main.db does not start with the ASTERKV1 magic line"
grep -q '你好' "$OUT/run/kv-main.db" || fail "kv-main.db does not hold the Chinese bytes"
ok 'magic line + raw UTF-8 on disk'

printf '%s\n' '[8/8] mutation: invalid JSON must be rejected'
cp stdlib/aster_std.ast "$OUT/std-mut.ast"
sed -i 's/if (kv_json_ok(val, vlen) == 0) {/if (0 == 1) {/' "$OUT/std-mut.ast"
grep -q 'if (0 == 1) {' "$OUT/std-mut.ast" || fail "the mutation did not apply"
"$ASTER" build-obj "$OUT/std-mut.ast" -o "$OUT/std-mut.o" >"$OUT/std-mut.log" 2>&1 \
    || fail "the mutated library did not build: $(tail -3 "$OUT/std-mut.log")"
"$ASTER" link-obj "$OUT/main.o" "$OUT/std-mut.o" "$OUT/json.o" \
    -o "$OUT/main-mut" >"$OUT/link-mut.log" 2>&1 \
    || fail "the mutated probe did not link: $(tail -2 "$OUT/link-mut.log")"
mkdir -p "$OUT/run-mut"
if (cd "$OUT/run-mut" && "$RUNNER" "$OUT/main-mut" >"$OUT/main-mut.out" 2>&1); then
    fail "the mutation was NOT caught: the probe passed with JSON validation disabled"
fi
grep -qF 'FAIL put-bad-json' "$OUT/main-mut.out" \
    || fail "the mutation failed oddly (no FAIL put-bad-json line): $(tail -5 "$OUT/main-mut.out")"
ok 'mutation caught (invalid JSON accepted -> probe fails)'

echo 'PASS: database segment 1 (pure Aster KV)'
