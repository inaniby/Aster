#!/bin/sh
# P5 R6 differential runner: C reference (host gcc, extracted
# td_runtime.c ranges, read-only) vs .ast runtime (aarch64 .so,
# qemu-aarch64). Same harness, same input sequence per mode;
# stdout+stderr+exit code must match exactly. Timing is bucketed in
# the harness (elapsed >= deadline); pool size is range-checked.
# Usage: run-differential.sh [mode...]  (default: all shared modes;
# delay/canary are .ast-only and checked by check-p5-r6.sh)
set -eu
REPO=$(cd "$(dirname "$0")/../.." && pwd)
ASTER=${ASTER:-$REPO/build/aster}
TD_DIR=${TD_RUNTIME_DIR:-$HOME/workspace/projects/TieDirect/src/runtime}
WORK=${P5_R6_WORK:-$(mktemp -d /tmp/p5-r6-diff.XXXXXX)}
mkdir -p "$WORK"
if [ -z "${KEEP_WORK:-}" ] && [ -z "${P5_R6_WORK:-}" ]; then
  trap 'rm -rf "$WORK"' EXIT
fi
echo "work: $WORK"
if [ ! -x "$ASTER" ]; then echo "FAIL: $ASTER missing (build aster first)" >&2; exit 1; fi
if [ ! -f "$TD_DIR/td_runtime.c" ]; then echo "FAIL: C reference not found" >&2; exit 1; fi
QEMU=/usr/bin/qemu-aarch64
QEMU_SYSROOT=/usr/aarch64-linux-gnu
CROSS_GCC=aarch64-linux-gnu-gcc
if ! command -v "$CROSS_GCC" >/dev/null 2>&1; then
  echo "FAIL: aarch64-linux-gnu-gcc missing (see AGENTS.md reinstall list)" >&2; exit 1
fi
if [ ! -x "$QEMU" ]; then echo "FAIL: $QEMU missing" >&2; exit 1; fi

TD_DIR="$TD_DIR" WORK="$WORK" python3 - <<'PY'
import os, sys
td = os.environ["TD_DIR"]; work = os.environ["WORK"]
lines = open(os.path.join(td, "td_runtime.c")).read().splitlines()
# R6 ranges; result constructors (R7-owned) are extracted into BOTH
# sides identically so td_bridge_complete is tested with real result
# objects without claiming the constructors as R6 .ast work.
ranges = [
    (5967, 6715, "第 4 阶段 C6"),
    (6716, 7119, "第 4 阶段 E3"),
    (7120, 7260, "桥第二批 B2-E6"),
    (7551, 7782, "第 4 阶段 C8"),
    (7783, 8392, "工作线程池"),
]
ctors = (7470, 7549, "按键：单字段事件")
def extract(rs, name):
    out = ["// extracted read-only from td_runtime.c"]
    for a, b, anchor in rs:
        if anchor not in "\n".join(lines[a - 1:a + 2]):
            sys.exit("FAIL: td_runtime.c:%d anchor %r not found (got %r)"
                     % (a, anchor, lines[a - 1]))
        out.append("// ---- td_runtime.c:%d-%d" % (a, b))
        out += lines[a - 1:b]
    open(os.path.join(work, name), "w").write("\n".join(out) + "\n")
    return sum(b - a + 1 for a, b, _ in rs)
n = extract(ranges + [ctors], "td_ref_fragment.c")
extract([ctors], "td_ref_ctors.c")
print("extracted %d lines (incl. %d ctor lines both sides)"
      % (n, ctors[1] - ctors[0] + 1))
PY
cp "$TD_DIR/td_runtime.h" "$TD_DIR/td_jni_cache.h" "$WORK/"

gcc -O1 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable \
  -DC_REF -I"$WORK" -o "$WORK/harness_ref" "$REPO/tools/p5-r6/harness.c" -pthread
"$ASTER" build-obj "$REPO/src/runtime/td_runtime_r6.ast" -o "$WORK/td_runtime_r6.o"
"$ASTER" build-so "$REPO/src/runtime/td_runtime_r6.ast" -o "$WORK/libtd_r6.so" \
  --soname libtd_r6.so
"$CROSS_GCC" -O1 -Wall -Wextra -Werror -DAST_BUILD -I"$WORK" \
  -o "$WORK/harness_ast" "$REPO/tools/p5-r6/harness.c" \
  -L"$WORK" -ltd_r6 -Wl,--export-dynamic -pthread -ldl
ln -sf "$QEMU_SYSROOT/lib/libc.so.6" "$WORK/libc.so"
ln -sf "$QEMU_SYSROOT/lib/libdl.so.2" "$WORK/libdl.so"

if [ "$#" -eq 0 ]; then set -- core bridge timer group pool dedicated ui; fi
fail=0
for mode in "$@"; do
  ref_rc=0; timeout 30 "$WORK/harness_ref" "$mode" >"$WORK/ref-$mode.out" 2>"$WORK/ref-$mode.err" || ref_rc=$?
  ast_rc=0; LD_LIBRARY_PATH="$WORK" timeout 30 "$QEMU" -L "$QEMU_SYSROOT" \
    "$WORK/harness_ast" "$mode" >"$WORK/ast-$mode.out" 2>"$WORK/ast-$mode.err" || ast_rc=$?
  grep -v '^qemu: uncaught target signal' "$WORK/ast-$mode.err" >"$WORK/ast-$mode.err.f" || true
  mv "$WORK/ast-$mode.err.f" "$WORK/ast-$mode.err"
  lines=$(wc -l <"$WORK/ref-$mode.out")
  if [ "$ref_rc" != "$ast_rc" ]; then
    echo "FAIL $mode: exit ref=$ref_rc ast=$ast_rc"; fail=1
    diff -u "$WORK/ref-$mode.out" "$WORK/ast-$mode.out" | head -60 || true
  elif ! diff -u "$WORK/ref-$mode.out" "$WORK/ast-$mode.out" >"$WORK/$mode.diff"; then
    echo "FAIL $mode: stdout diff (first 60 lines):"; head -60 "$WORK/$mode.diff"; fail=1
  elif ! diff -u "$WORK/ref-$mode.err" "$WORK/ast-$mode.err" >"$WORK/$mode.err.diff"; then
    echo "FAIL $mode: stderr diff:"; cat "$WORK/$mode.err.diff"; fail=1
  else
    echo "PASS $mode (exit=$ref_rc, $lines transcript lines identical)"
  fi
done
exit $fail
