#!/bin/sh
# P5b R1 check: .ast pure-logic runtime (memory/strings/arrays +
# panic) differentially against the verbatim-extracted C reference.
# Same diff_main inputs on both sides; stdout/stderr/exit must be
# byte-identical. Also asserts the R1 exported symbol set in the
# production-shape .so (Aster link-so of the PIC objects).
# Usage: sh tools/check-p5-r1.sh   (env: ASTER, TD_RUNTIME_DIR)
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d /tmp/check-p5-r1.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
. "$ROOT/tools/p5-r1r2/build_diff.sh" "$TMP"

fail=0
check_diff() { # check_diff <label> <ref-file> <ast-file>
    if diff -u "$2" "$3" > "$TMP/diff.txt"; then
        echo "PASS $1"
    else
        echo "FAIL $1"; cat "$TMP/diff.txt"; fail=1
    fi
}

echo "[r1] main differential (alloc/strlen/strcmp/strings/array)"
$QEMU_RUN "$AST_BIN" r1 > "$TMP/ast.out" 2> "$TMP/ast.err"; ac=$?
$QEMU_RUN "$REF_BIN" r1 > "$TMP/ref.out" 2> "$TMP/ref.err"; rc=$?
[ "$ac" = "$rc" ] || { echo "FAIL r1 exit ast=$ac ref=$rc"; fail=1; }
check_diff "r1 stdout" "$TMP/ref.out" "$TMP/ast.out"
check_diff "r1 stderr" "$TMP/ref.err" "$TMP/ast.err"
grep -a '^CASES' "$TMP/ast.out"

echo "[r1] panic + allocation-failure traps (stderr + abort code)"
for m in panic:0:3:42 panic:1:0:0 panic:2:-5:7 panic:3:100:200 \
         panic:4:0:0 allocfail-concat allocfail-cstr; do
    ac=0; $QEMU_RUN "$AST_BIN" "$m" > "$TMP/ast.out" 2> "$TMP/ast.err" || ac=$?
    rc=0; $QEMU_RUN "$REF_BIN" "$m" > "$TMP/ref.out" 2> "$TMP/ref.err" || rc=$?
    [ "$ac" = "$rc" ] || { echo "FAIL $m exit ast=$ac ref=$rc"; fail=1; }
    check_diff "$m stdout" "$TMP/ref.out" "$TMP/ast.out"
    check_diff "$m stderr" "$TMP/ref.err" "$TMP/ast.err"
done

echo "[r1] string-table absence shapes (weak-symbol semantics)"
for v in TD_NO_STRTAB TD_NO_STRTAB_COUNT; do
    $QEMU_RUN "$TMP/ast-$v" strtab > "$TMP/ast.out" 2> "$TMP/ast.err"
    $QEMU_RUN "$TMP/ref-$v" strtab > "$TMP/ref.out" 2> "$TMP/ref.err"
    check_diff "$v stdout" "$TMP/ref.out" "$TMP/ast.out"
    check_diff "$v stderr" "$TMP/ref.err" "$TMP/ast.err"
done

echo "[r1] exported symbols in production .so (Aster link-so)"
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
for sym in td_alloc td_strlen td_strcmp td_string_from_utf8 \
           td_string_concat td_string_eq td_string_from_cstr \
           td_array_new td_panic_null td_panic_bounds td_panic_cast \
           td_panic_div_zero td_panic_alloc; do
    if grep -qx "$sym" "$TMP/exports.txt"; then
        echo "PASS export $sym"
    else
        echo "FAIL export $sym missing"; fail=1
    fi
done
echo "[r1] DT_NEEDED:"; readelf -d "$TMP/libtd_r1r2.so" | grep NEEDED
echo "[r1] undefined imports:"
readelf --dyn-syms -W "$TMP/libtd_r1r2.so" \
    | awk '$7 == "UND" && $8 != "" {print $8}' | sort -u

[ "$fail" = 0 ] && echo "CHECK-P5-R1 PASS" || echo "CHECK-P5-R1 FAIL"
exit "$fail"
