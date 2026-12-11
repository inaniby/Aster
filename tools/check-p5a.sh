#!/bin/sh
# check-p5a.sh -- P5a language-capability checks (MASTER-PLAN P5a #1-#11).
#
# Usage: sh tools/check-p5a.sh <aster-binary> [old-aster-binary]
#   The optional second binary is the pre-P5a compiler (aster-t
#   91e94a1): the new typed-pointer form and the AKeyEvent/
#   AMotionEvent DT_NEEDED mapping must FAIL there and pass here
#   (old-fail/new-pass regression evidence). Without it those two
#   legs are skipped and said so.
#
# What runs: pointer-arithmetic positive/negative cases, DT_NEEDED
# mapping for every extern family, the combined minimal case
# (tools/p5a/p5a_case.ast: libc, callback table, TLS/global, JNI
# table call, pthread+mutex+cond, eventfd/clock/file, dlopen probe,
# td_log fixed-arity shape, bitcast bypass) under qemu-aarch64, and
# the independent struct-offset verification
# (tools/check-p5a-struct-offsets.py). Host note: there is no
# libandroid under glibc/qemu, so the dlopen probe asserts the
# missing-library path on host and the present-symbol path against
# libc; on device libandroid.so resolves instead.
set -eu
ASTER=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
OLD=${2:-}
cd "$(dirname "$0")/.."
WORK=$(mktemp -d /tmp/check-p5a.XXXXXX)
trap 'rm -rf "$WORK"' EXIT HUP INT TERM
QEMU=/usr/bin/qemu-aarch64

pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

# ---- #7 pointer arithmetic: positives compile, negatives refuse ----
cat > "$WORK/ptr_ok.ast" <<'SRC'
struct S { a: i64, b: i64 }
fn f(p: ptr<S>, n: i32) : i64 { return (p + 8).b + (p - n).a; }
fn g(p: ptr) : ptr { p += 8; p -= 4; return 4 + p; }
fn main() : i32 { return 0; }
SRC
"$ASTER" build-elf "$WORK/ptr_ok.ast" -o "$WORK/ptr_ok" >/dev/null \
    || fail "ptr +/- i32 positive case rejected"
pass "#7 ptr +/- i32 (byte offset, typed result, compound, reversed)"

for spec in \
    'ptr+ptr|fn f(p: ptr, q: ptr) : ptr { return p + q; }' \
    'i32-ptr|fn f(p: ptr) : ptr { return 8 - p; }' \
    'ptr+i64|fn f(p: ptr, n: i64) : ptr { return p + n; }' \
    'ptr+bool|fn f(p: ptr, n: bool) : ptr { return p + n; }' \
    'ptr-bool|fn f(p: ptr, n: bool) : ptr { return p - n; }' \
    'neg-ptr|fn f(p: ptr) : ptr { return -p; }' ; do
    name=${spec%%|*}; body=${spec#*|}
    printf '%s\nfn main() : i32 { return 0; }\n' "$body" > "$WORK/neg.ast"
    if "$ASTER" build-elf "$WORK/neg.ast" -o "$WORK/neg" >/dev/null 2>&1; then
        fail "#7 negative case accepted: $name"
    fi
    pass "#7 negative case rejected: $name"
done
# ptr - ptr is the shipped element-count difference (v0.23.57-dev),
# deliberately retained; see P5A-LOG.md deviation note.
printf 'fn f(p: ptr, q: ptr) : i32 { return p - q; }\nfn main() : i32 { return 0; }\n' \
    > "$WORK/diff.ast"
"$ASTER" build-elf "$WORK/diff.ast" -o "$WORK/diff" >/dev/null \
    || fail "ptr - ptr difference regressed"
pass "#7 ptr - ptr element-count difference retained (shipped feature)"

# ---- #1/#6/#11 DT_NEEDED mapping per extern family ----
needed_of() {  # $1 = source body; echoes sorted DT_NEEDED list
    printf '%s\n' "$1" > "$WORK/needed.ast"
    "$ASTER" build-so "$WORK/needed.ast" -o "$WORK/libneeded.so" \
        --soname libneeded.so >/dev/null
    readelf -d "$WORK/libneeded.so" | sed -n 's/.*Shared library: \[\(.*\)\]/\1/p' | sort | tr '\n' ' '
}
check_needed() {  # $1 label, $2 body, $3 expected
    got=$(needed_of "$2")
    [ "$got" = "$3" ] || fail "DT_NEEDED $1: got [$got] want [$3]"
    pass "DT_NEEDED $1 -> $3"
}
check_needed "pthread/eventfd/clock/file (libc)" '
extern fn pthread_create(t: ptr, a: ptr, s: ptr, arg: ptr) : i32;
extern fn eventfd(i: i32, f: i32) : i32;
extern fn clock_gettime(c: i32, ts: ptr) : i32;
extern fn fopen(p: ptr, m: ptr) : ptr;
fn use_it() : i32 { return pthread_create(0,0,0,0) + eventfd(0,0) + clock_gettime(1,0) + i32(fopen("x","w") != 0); }
' 'libc.so '
check_needed "libandroid (looper/input/window/key/motion)" '
extern fn ALooper_prepare(o: i32) : ptr;
extern fn AInputQueue_getEvent(q: ptr, e: ptr) : i32;
extern fn AKeyEvent_getAction(e: ptr) : i32;
extern fn AMotionEvent_getAction(e: ptr) : i32;
extern fn ANativeWindow_getWidth(w: ptr) : i32;
fn use_it() : i32 { return AKeyEvent_getAction(0) + AMotionEvent_getAction(0) + ANativeWindow_getWidth(0) + AInputQueue_getEvent(0,0) + i32(ALooper_prepare(0) != 0); }
' 'libandroid.so '
check_needed "liblog" '
extern fn __android_log_print(p: i32, t: ptr, f: ptr, m: ptr) : i32;
fn use_it() : i32 { return __android_log_print(4, "t", "%s", "m"); }
' 'liblog.so '
check_needed "libdl (dlopen/dlsym probe)" '
extern fn dlopen(n: ptr, f: i32) : ptr;
extern fn dlsym(h: ptr, s: ptr) : ptr;
fn use_it() : i32 { return i32(dlsym(dlopen("x", 2), "y") != 0); }
' 'libdl.so '

# ---- old-fail / new-pass regressions ----
if [ -n "$OLD" ]; then
    if "$OLD" build-elf "$WORK/ptr_ok.ast" -o "$WORK/ptr_old" >/dev/null 2>&1; then
        fail "old compiler accepted typed (p + 8).b; regression leg is void"
    fi
    pass "old-fail: typed ptr arithmetic rejected by pre-P5a compiler"
    printf '%s\n' '
extern fn AKeyEvent_getAction(e: ptr) : i32;
fn use_it() : i32 { return AKeyEvent_getAction(0); }
' > "$WORK/old_needed.ast"
    "$OLD" build-so "$WORK/old_needed.ast" -o "$WORK/libold.so" \
        --soname libold.so >/dev/null
    if readelf -d "$WORK/libold.so" | grep -q 'libandroid\.so'; then
        fail "old compiler already mapped AKeyEvent to libandroid; leg is void"
    fi
    pass "old-fail: AKeyEvent_* mapped to libc.so by pre-P5a compiler"
else
    echo "SKIP: no old compiler given; old-fail legs not run"
fi

# ---- combined minimal case under qemu ----
"$ASTER" build-so tools/p5a/p5a_case.ast -o "$WORK/libp5a_case.so" \
    --soname libp5a_case.so >/dev/null
# guest aliases for the Android sonames Aster emits (libc.so/libdl.so)
ln -sf /usr/aarch64-linux-gnu/lib/libc.so.6 "$WORK/libc.so"
ln -sf /usr/aarch64-linux-gnu/lib/libdl.so.2 "$WORK/libdl.so"
aarch64-linux-gnu-gcc -O1 -Wall -Wextra -Werror tools/p5a/harness.c -ldl \
    -o "$WORK/harness"
LD_LIBRARY_PATH="$WORK" "$QEMU" -L /usr/aarch64-linux-gnu \
    "$WORK/harness" "$WORK/libp5a_case.so" "$WORK/p5a-file.txt" \
    > "$WORK/run.out" 2> "$WORK/run.err" \
    || { cat "$WORK/run.out" "$WORK/run.err" >&2; fail "p5a_case run"; }
cat "$WORK/run.out"
grep -q 'p5a td_log fixed-arity ok' "$WORK/run.err" || fail "td_log shape output"
grep -q 'p5a-file-ok' "$WORK/p5a-file.txt" || fail "fopen/fwrite file content"
pass "#1/#3/#4/#5/#6/#8/#9/#10/#11 combined case (qemu, pthread+cond+TLS+JNI table+dlopen+eventfd)"

# ---- #2 struct offsets, independently derived ----
python3 tools/check-p5a-struct-offsets.py "$ASTER" "$WORK/offsets" \
    > "$WORK/offsets.out" || { cat "$WORK/offsets.out" >&2; fail "struct offsets"; }
tail -1 "$WORK/offsets.out"
pass "#2 struct offsets (NDK clang + extracted td_runtime C vs Aster layout)"

echo "ALL P5A CHECKS PASS"
