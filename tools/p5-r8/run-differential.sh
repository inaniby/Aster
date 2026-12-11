#!/bin/sh
# P5 R8 differential runner: gap-batch functions (debug log/probe,
# task event, activity fields, bridge_next_*, bridge_result_*).
# C reference (host gcc, verbatim-extracted td_runtime.c ranges,
# read-only) vs .ast (td_runtime_r8.ast build-so, aarch64 harness,
# qemu-aarch64). Same harness/inputs; stdout+stderr+exit must match.
# Modes: r8 (string table present), nostrtab (table absent both
# sides: C weak symbol vs .ast dlsym probe).
set -eu
REPO=$(cd "$(dirname "$0")/../.." && pwd)
ASTER=${ASTER:-$REPO/aster}
TD_DIR=${TD_RUNTIME_DIR:-$HOME/workspace/projects/TieDirect/src/runtime}
WORK=$(mktemp -d /tmp/p5-r8-diff.XXXXXX)
if [ -z "${KEEP_WORK:-}" ]; then trap 'rm -rf "$WORK"' EXIT; fi
echo "work: $WORK"
if [ ! -x "$ASTER" ]; then echo "FAIL: aster not built at $ASTER" >&2; exit 1; fi
if [ ! -f "$TD_DIR/td_runtime.c" ]; then
  echo "FAIL: C reference not found at $TD_DIR/td_runtime.c" >&2; exit 1
fi
CROSS_GCC=aarch64-linux-gnu-gcc
QEMU_SYSROOT=/usr/aarch64-linux-gnu
QEMU=/usr/bin/qemu-aarch64
command -v "$CROSS_GCC" >/dev/null 2>&1 || { echo "FAIL: $CROSS_GCC missing" >&2; exit 1; }
[ -x "$QEMU" ] || { echo "FAIL: $QEMU missing" >&2; exit 1; }

TD_DIR="$TD_DIR" WORK="$WORK" python3 - <<'PY'
import os, sys
td = os.environ["TD_DIR"]; work = os.environ["WORK"]
lines = open(os.path.join(td, "td_runtime.c")).read().splitlines()
ranges = [
    (2085, 2216, "void td_on_debug_log"),
    (3563, 3578, "void td_on_task_event"),
    (3806, 4002, "static const char* td_field_name_from_table"),
    (7272, 7549, "static void* td_bridge_next_register"),
]
out = ["// extracted read-only from td_runtime.c (R8 gap ranges)"]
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

"$ASTER" build-obj "$REPO/src/runtime/td_runtime_r8.ast" \
  -o "$WORK/td_runtime_r8.o" >/dev/null
"$ASTER" build-so "$REPO/src/runtime/td_runtime_r8.ast" \
  -o "$WORK/libtd_r8.so" --soname libtd_r8.so >/dev/null
ln -sf "$QEMU_SYSROOT/lib/libc.so.6" "$WORK/libc.so"
ln -sf "$QEMU_SYSROOT/lib/libdl.so.2" "$WORK/libdl.so"

fail=0
for variant in "" "-DNO_STRTAB"; do
  suffix=$(echo "$variant" | tr -d '-')
  gcc -O1 -Wall -Wextra -Werror -Wno-unused-function \
    -Wno-unused-variable -Wno-address -DC_REF $variant -I"$WORK" \
    -o "$WORK/harness_ref$suffix" "$REPO/tools/p5-r8/harness.c" \
    -Wl,--export-dynamic
  "$CROSS_GCC" -O1 -Wall -Wextra -Werror -Wno-unused-function \
    -Wno-unused-variable -fno-stack-protector -DAST_BUILD $variant -I"$WORK" \
    -o "$WORK/harness_ast$suffix" "$REPO/tools/p5-r8/harness.c" \
    -L"$WORK" -ltd_r8 "$QEMU_SYSROOT/lib/libc.so.6" "$QEMU_SYSROOT/lib/libdl.so.2" -Wl,--export-dynamic
  if [ -z "$variant" ]; then mode=r8; else mode=nostrtab; fi
  ref_rc=0; "$WORK/harness_ref$suffix" "$mode" \
    >"$WORK/ref-$mode.out" 2>"$WORK/ref-$mode.err" || ref_rc=$?
  ast_rc=0; LD_LIBRARY_PATH="$WORK" "$QEMU" -L "$QEMU_SYSROOT" \
    "$WORK/harness_ast$suffix" "$mode" \
    >"$WORK/ast-$mode.out" 2>"$WORK/ast-$mode.err" || ast_rc=$?
  lines=$(wc -l <"$WORK/ref-$mode.out")
  if [ "$ref_rc" != "$ast_rc" ]; then
    echo "FAIL $mode: exit ref=$ref_rc ast=$ast_rc"; fail=1
  elif ! diff -u "$WORK/ref-$mode.out" "$WORK/ast-$mode.out" \
      >"$WORK/$mode.diff"; then
    echo "FAIL $mode: stdout diff (first 60 lines):"
    head -60 "$WORK/$mode.diff"; fail=1
  elif ! diff -u "$WORK/ref-$mode.err" "$WORK/ast-$mode.err" \
      >"$WORK/$mode.err.diff"; then
    echo "FAIL $mode: stderr diff:"; cat "$WORK/$mode.err.diff"; fail=1
  else
    echo "PASS $mode (exit=$ref_rc, $lines transcript lines identical)"
  fi
done
if [ -n "${P5_WORK_OUT:-}" ]; then
  cp "$WORK/td_runtime_r8.o" "$WORK/libtd_r8.so" "$P5_WORK_OUT/"
fi
exit $fail
