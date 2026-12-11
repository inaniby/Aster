#!/bin/sh
# P5b R2 check: .ast log/time/file runtime differentially against
# the verbatim-extracted C reference. Three output routes compared
# line by line: logcat (stub liblog capture; C side compiled with
# __ANDROID__, .ast side dlopen-probes the stub), stderr/stdout
# (host route), and the test-log.txt mirror (timestamps normalized,
# format separately asserted). Integer-to-text, log timestamp,
# deadline arithmetic/comparison and now-shapes ride the same
# diff_main. Concurrent writers assert mirror + stderr line
# integrity (1000 lines, no interleave).
# Usage: sh tools/check-p5-r2.sh   (env: ASTER, TD_RUNTIME_DIR)
# R1 must pass first (tools/check-p5-r1.sh); this script does not
# re-run it.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d /tmp/check-p5-r2.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
. "$ROOT/tools/p5-r1r2/build_diff.sh" "$TMP"

fail=0
check_diff() {
    if diff -u "$2" "$3" > "$TMP/diff.txt"; then
        echo "PASS $1"
    else
        echo "FAIL $1"; cat "$TMP/diff.txt"; fail=1
    fi
}
norm_log() { # norm_log <test-log.txt> <out>
    sed -E 's/^[0-9]{2}:[0-9]{2}:[0-9]{2}\.[0-9]{3}/TS/' "$1" > "$2"
}

echo "[r2] host route: td_log/td_print/int-text/time/deadline + mirror"
mkdir -p "$TMP/dir-ast" "$TMP/dir-ref"
$QEMU_RUN "$AST_BIN" r2 "$TMP/dir-ast" > "$TMP/ast.out" 2> "$TMP/ast.err"; ac=$?
$QEMU_RUN "$REF_BIN" r2 "$TMP/dir-ref" > "$TMP/ref.out" 2> "$TMP/ref.err"; rc=$?
[ "$ac" = "$rc" ] || { echo "FAIL r2 exit ast=$ac ref=$rc"; fail=1; }
check_diff "r2 stdout" "$TMP/ref.out" "$TMP/ast.out"
check_diff "r2 stderr" "$TMP/ref.err" "$TMP/ast.err"
norm_log "$TMP/dir-ast/test-log.txt" "$TMP/ast-log.norm"
norm_log "$TMP/dir-ref/test-log.txt" "$TMP/ref-log.norm"
check_diff "r2 test-log.txt (normalized)" "$TMP/ref-log.norm" "$TMP/ast-log.norm"
grep -a '^CASES' "$TMP/ast.out"
# Timestamp format on the raw mirror (before normalization).
if grep -qE '^[0-9]{2}:[0-9]{2}:[0-9]{2}\.[0-9]{3} [IW] ' \
        "$TMP/dir-ast/test-log.txt"; then
    echo "PASS r2 mirror timestamp format"
else
    echo "FAIL r2 mirror timestamp format"; fail=1
fi

echo "[r2] logcat route: stub liblog capture (prio|tag|message)"
mkdir -p "$TMP/dir-ast2" "$TMP/dir-ref2"
TD_STUB_LOG="$TMP/cap-ast.txt" LD_LIBRARY_PATH="$STUB_DIR" \
    $QEMU_RUN "$AST_BIN" logcat "$TMP/dir-ast2" \
    > "$TMP/ast.out" 2> "$TMP/ast.err"; ac=$?
TD_STUB_LOG="$TMP/cap-ref.txt" \
    $QEMU_RUN "$REF_ANDROID_BIN" logcat "$TMP/dir-ref2" \
    > "$TMP/ref.out" 2> "$TMP/ref.err"; rc=$?
[ "$ac" = "$rc" ] || { echo "FAIL logcat exit ast=$ac ref=$rc"; fail=1; }
check_diff "logcat capture" "$TMP/cap-ref.txt" "$TMP/cap-ast.txt"
check_diff "logcat stdout" "$TMP/ref.out" "$TMP/ast.out"
check_diff "logcat stderr (must be empty)" "$TMP/ref.err" "$TMP/ast.err"
norm_log "$TMP/dir-ast2/test-log.txt" "$TMP/ast-log.norm"
norm_log "$TMP/dir-ref2/test-log.txt" "$TMP/ref-log.norm"
check_diff "logcat test-log.txt (normalized)" \
    "$TMP/ref-log.norm" "$TMP/ast-log.norm"
cat "$TMP/cap-ast.txt"

echo "[r2] panic on the logcat route (FATAL priority)"
rm -f "$TMP/cap-ast.txt" "$TMP/cap-ref.txt"
ac=0; TD_STUB_LOG="$TMP/cap-ast.txt" LD_LIBRARY_PATH="$STUB_DIR" \
    $QEMU_RUN "$AST_BIN" panic:0:3:42 > "$TMP/ast.out" 2> "$TMP/ast.err" || ac=$?
rc=0; TD_STUB_LOG="$TMP/cap-ref.txt" \
    $QEMU_RUN "$REF_ANDROID_BIN" panic:0:3:42 \
    > "$TMP/ref.out" 2> "$TMP/ref.err" || rc=$?
[ "$ac" = "$rc" ] || { echo "FAIL panic-logcat exit ast=$ac ref=$rc"; fail=1; }
check_diff "panic logcat capture" "$TMP/cap-ref.txt" "$TMP/cap-ast.txt"
check_diff "panic logcat stderr" "$TMP/ref.err" "$TMP/ast.err"
cat "$TMP/cap-ast.txt"

echo "[r2] concurrent writers: 4 threads x 250 td_log lines"
mkdir -p "$TMP/dir-ast3" "$TMP/dir-ref3"
$QEMU_RUN "$AST_BIN" threads "$TMP/dir-ast3" \
    > "$TMP/ast.out" 2> "$TMP/ast.err"
$QEMU_RUN "$REF_BIN" threads "$TMP/dir-ref3" \
    > "$TMP/ref.out" 2> "$TMP/ref.err"
for side in ast ref; do
    n=$(wc -l < "$TMP/dir-${side}3/test-log.txt")
    bad=$(grep -cvE '^[0-9]{2}:[0-9]{2}:[0-9]{2}\.[0-9]{3} I thread line$' \
        "$TMP/dir-${side}3/test-log.txt" || true)
    e=$(wc -l < "$TMP/$side.err")
    ebad=$(grep -cvE '^TieDirect info: thread line$' "$TMP/$side.err" || true)
    echo "threads $side: mirror=$n bad=$bad stderr=$e stderr_bad=$ebad"
    [ "$n" = 1000 ] && [ "$bad" = 0 ] && [ "$e" = 1000 ] && [ "$ebad" = 0 ] \
        || { echo "FAIL threads $side"; fail=1; }
done

echo "[r2] exported symbols in production .so (Aster link-so)"
"$ASTER" build-obj --pic "$ROOT/src/runtime/td_runtime_r1.ast" \
    -o "$TMP/r1-pic.o" >/dev/null
"$ASTER" build-obj --pic "$ROOT/src/runtime/td_runtime_r2.ast" \
    -o "$TMP/r2-pic.o" >/dev/null
"$ASTER" build-obj --pic "$ROOT/src/runtime/td_runtime_common.ast" \
    -o "$TMP/common-pic.o" >/dev/null
"$ASTER" link-so "$TMP/r1-pic.o" "$TMP/r2-pic.o" "$TMP/common-pic.o" \
    -o "$TMP/libtd_r1r2.so" --soname libtd_r1r2.so >/dev/null
readelf --dyn-syms -W "$TMP/libtd_r1r2.so" \
    | awk '$7 != "UND" && $4 == "FUNC" {print $8}' \
    | sed 's/@.*//' | sort -u > "$TMP/exports.txt"
for sym in td_print td_log_code_call_fail td_test_log_init_with_dir \
           td_test_log_close td_log td_i64_to_text \
           td_format_log_timestamp td_now_realtime td_now_monotonic \
           td_deadline_add_ms td_deadline_cmp; do
    if grep -qx "$sym" "$TMP/exports.txt"; then
        echo "PASS export $sym"
    else
        echo "FAIL export $sym missing"; fail=1
    fi
done
echo "[r2] all defined FUNC exports:"
cat "$TMP/exports.txt"

[ "$fail" = 0 ] && echo "CHECK-P5-R2 PASS" || echo "CHECK-P5-R2 FAIL"
exit "$fail"
