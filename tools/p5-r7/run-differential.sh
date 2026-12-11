#!/bin/sh
# P5 R7 differential runner: C reference (host gcc, extracted
# td_runtime.c fragment R3/R4+R7 ranges, read-only) vs .ast runtime
# (amalgamated r3+r4+r7 build-so, aarch64 harness, qemu-aarch64).
# Same inputs; stdout+stderr+exit must match per mode/build variant.
# Usage: run-differential.sh [mode...]   (default: r7 r7-nojs)
# r7-nojs is built twice: with and without the __td_js_methods table
# (C weak symbol vs .ast dlsym probe absent-table semantics).
set -eu
REPO=$(cd "$(dirname "$0")/../.." && pwd)
ASTER=${ASTER:-$REPO/build/aster}
TD_DIR=${TD_RUNTIME_DIR:-$HOME/workspace/projects/TieDirect/src/runtime}
WORK=$(mktemp -d /tmp/p5-r7-diff.XXXXXX)
if [ -z "${KEEP_WORK:-}" ]; then trap 'rm -rf "$WORK"' EXIT; fi
echo "work: $WORK"
if [ ! -x "$ASTER" ]; then echo "FAIL: aster not built at $ASTER" >&2; exit 1; fi
if [ ! -f "$TD_DIR/td_runtime.c" ]; then
  echo "FAIL: C reference not found at $TD_DIR/td_runtime.c" >&2; exit 1
fi
CROSS_GCC=aarch64-linux-gnu-gcc
QEMU_SYSROOT=/usr/aarch64-linux-gnu
if ! command -v aarch64-linux-gnu-gcc >/dev/null 2>&1; then
  echo "FAIL: aarch64-linux-gnu-gcc missing" >&2; exit 1
fi
QEMU=/usr/bin/qemu-aarch64
if [ ! -x "$QEMU" ]; then echo "FAIL: $QEMU missing" >&2; exit 1; fi

TD_DIR="$TD_DIR" WORK="$WORK" python3 - <<'PY'
import os, sys
td = os.environ["TD_DIR"]; work = os.environ["WORK"]
lines = open(os.path.join(td, "td_runtime.c")).read().splitlines()
ranges = [
    (162, 284, "JNIEnv* function-table slot indices"),
    (506, 695, "TD_EVENT_REGISTRY_MAX"),
    (707, 1767, "runtime only declares them"),
    (2269, 2490, "td_register_template_natives"),
    (2864, 3551, "Pending-callback tables"),
    (3580, 3634, "td_on_overlay_touch"),
    (4003, 4798, "td_request_permission_issue"),
    (4799, 5364, "td_check_permission"),
    (5365, 5847, "td_system_register_receiver"),
    (5848, 5901, "td_bridge_fail_handle"),
    (5936, 5965, "td_test_reset_receiver"),
]
out = ["// extracted read-only from td_runtime.c (R3/R4+R7 ranges)"]
for a, b, anchor in ranges:
    if anchor not in "\n".join(lines[a - 1:a + 2]):
        sys.exit("FAIL: td_runtime.c:%d anchor %r not found (got %r)"
                 % (a, anchor, lines[a - 1]))
    out.append("// ---- td_runtime.c:%d-%d" % (a, b))
    out += lines[a - 1:b]
open(os.path.join(work, "td_ref_fragment.c"), "w").write("\n".join(out) + "\n")
print("extracted %d lines" % sum(b - a + 1 for a, b, _ in ranges))
PY
cp "$TD_DIR/td_runtime.h" "$TD_DIR/td_jni_cache.h" "$WORK/"

# .ast: per-file object (symbol check) + amalgamated r3+r4+r7 .so
# (duplicate extern/const decls stripped; see r34 runner for why).
"$ASTER" build-obj "$REPO/src/runtime/td_runtime_r7.ast" -o "$WORK/td_runtime_r7.o"
REPO="$REPO" WORK="$WORK" python3 - <<'PY'
import os, re
repo, work = os.environ["REPO"], os.environ["WORK"]
parts = []
seen_fn, seen_const, seen_let = set(), set(), set()
defined, defined_let = set(), set()
for name in ("td_runtime_common.ast", "td_runtime_r3.ast", "td_runtime_r4.ast", "td_runtime_r7.ast"):
    src = open(os.path.join(repo, "src/runtime", name)).read()
    defined |= set(re.findall(r"^fn (\w+)", src, re.M))
    defined_let |= set(re.findall(r"^(?:tls )?let (\w+)", src, re.M))
for name in ("td_runtime_common.ast", "td_runtime_r3.ast", "td_runtime_r4.ast", "td_runtime_r7.ast"):
    src = open(os.path.join(repo, "src/runtime", name)).read()
    kept = []
    for line in src.splitlines():
        m = re.match(r"^extern fn (\w+)", line)
        if m:
            if m.group(1) in seen_fn or m.group(1) in defined:
                continue
            seen_fn.add(m.group(1))
        m = re.match(r"^extern let (\w+)", line)
        if m:
            if m.group(1) in seen_let or m.group(1) in defined_let:
                continue
            seen_let.add(m.group(1))
        m = re.match(r"^fn (\w+)", line)
        if m:
            seen_fn.add(m.group(1))
        m = re.match(r"^const (\w+)", line)
        if m:
            if m.group(1) in seen_const:
                continue
            seen_const.add(m.group(1))
        kept.append(line)
    parts.append("\n".join(kept))
open(os.path.join(work, "td_runtime_r347.ast"), "w").write("\n".join(parts) + "\n")
PY
"$ASTER" build-so "$WORK/td_runtime_r347.ast" -o "$WORK/libtd_r347.so" \
  --soname libtd_r347.so
ln -sf "$QEMU_SYSROOT/lib/libc.so.6" "$WORK/libc.so"
ln -sf "$QEMU_SYSROOT/lib/libdl.so.2" "$WORK/libdl.so"

fail=0
run_pair() {
  variant=$1; mode=$2
  ref_rc=0; "$WORK/harness_ref$variant" "$mode" >"$WORK/ref$variant-$mode.out" 2>"$WORK/ref$variant-$mode.err" || ref_rc=$?
  ast_rc=0; LD_LIBRARY_PATH="$WORK" "$QEMU" -L "$QEMU_SYSROOT" \
    "$WORK/harness_ast$variant" "$mode" >"$WORK/ast$variant-$mode.out" 2>"$WORK/ast$variant-$mode.err" || ast_rc=$?
  grep -v '^qemu: uncaught target signal' "$WORK/ast$variant-$mode.err" >"$WORK/e.f" || true
  mv "$WORK/e.f" "$WORK/ast$variant-$mode.err"
  lines=$(wc -l <"$WORK/ref$variant-$mode.out")
  cases=$(grep -c '^CASE ' "$WORK/ref$variant-$mode.out" || true)
  if [ "$ref_rc" != "$ast_rc" ]; then
    echo "FAIL $variant $mode: exit ref=$ref_rc ast=$ast_rc"; fail=1
  elif ! diff -u "$WORK/ref$variant-$mode.out" "$WORK/ast$variant-$mode.out" >"$WORK/$variant-$mode.diff"; then
    echo "FAIL $variant $mode: stdout diff (first 80 lines):"
    head -80 "$WORK/$variant-$mode.diff"; fail=1
  elif ! diff -u "$WORK/ref$variant-$mode.err" "$WORK/ast$variant-$mode.err"; then
    echo "FAIL $variant $mode: stderr diff"; fail=1
  else
    echo "PASS $variant $mode (exit=$ref_rc, $lines transcript lines, $cases CASE lines identical)"
  fi
}
for variant in "" "-nojs"; do
  defs=""
  if [ "$variant" = "-nojs" ]; then defs="-DNO_JS_TABLE"; fi
  # shellcheck disable=SC2086
  gcc -O1 -Wall -Wextra -Werror -Wno-unused-variable -Wno-unused-function -Wno-address \
    $defs -DC_REF -I"$WORK" -o "$WORK/harness_ref$variant" \
    "$REPO/tools/p5-r7/harness.c" -ldl
  # shellcheck disable=SC2086
  "$CROSS_GCC" -O1 -fno-stack-protector -Wall -Wextra -Werror -Wno-unused-variable \
    -Wno-unused-function $defs -DAST_BUILD -I"$WORK" \
    -o "$WORK/harness_ast$variant" "$REPO/tools/p5-r7/harness.c" \
    -L"$WORK" -ltd_r347 -Wl,--export-dynamic
done
if [ $# -eq 0 ]; then set -- r7 r7-nojs; fi
for mode in "$@"; do
  if [ "$mode" = "r7-nojs" ]; then
    run_pair "" "$mode"
    run_pair "-nojs" "$mode"
  else
    run_pair "" "$mode"
  fi
done
if [ -n "${P5_WORK_OUT:-}" ]; then
  cp "$WORK/td_runtime_r7.o" "$WORK/libtd_r347.so" "$P5_WORK_OUT/"
  cp "$WORK"/ref-*.out "$P5_WORK_OUT/" 2>/dev/null || true
fi
exit $fail
