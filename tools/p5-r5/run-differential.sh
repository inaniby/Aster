#!/bin/sh
# P5 R5 differential runner: C reference (host gcc, extracted
# td_runtime.c fragment, read-only) vs .ast runtime (R3+R4+R5
# amalgamated .so, qemu-aarch64). Modes: present (stub libandroid),
# missing (no libandroid), partial (AMotionEvent_getY absent),
# noformat (ANativeWindow_getFormat/setBuffersGeometry absent).
# Same input sequence; stdout+stderr+exit code must match exactly.
# Usage: run-differential.sh <mode> [mode...]
# Env: ASTER, TD_RUNTIME_DIR, KEEP_WORK=1, P5_WORK_OUT.
set -eu
REPO=$(cd "$(dirname "$0")/../.." && pwd)
ASTER=${ASTER:-$REPO/build/aster}
TD_DIR=${TD_RUNTIME_DIR:-$HOME/workspace/projects/TieDirect/src/runtime}
WORK=$(mktemp -d /tmp/p5-r5-diff.XXXXXX)
if [ -z "${KEEP_WORK:-}" ]; then trap 'rm -rf "$WORK"' EXIT; fi
echo "work: $WORK"

if [ ! -x "$ASTER" ]; then
  echo "FAIL: aster binary not found at $ASTER (build it first)" >&2
  exit 1
fi
if [ ! -f "$TD_DIR/td_runtime.c" ]; then
  echo "FAIL: C reference not found at $TD_DIR/td_runtime.c" >&2
  exit 1
fi
CROSS_GCC=aarch64-linux-gnu-gcc
QEMU_SYSROOT=/usr/aarch64-linux-gnu
QEMU=/usr/bin/qemu-aarch64
if [ ! -x "$QEMU" ]; then
  echo "FAIL: $QEMU missing (see AGENTS.md reinstall list)" >&2
  exit 1
fi

# Extract the R5 ranges from the C reference (never modified).
# Anchors guard against line drift. Order matters: JNI layer and
# events first, then carrier/input/window, pack/forwarder helpers,
# dispatchers, destroy/reset.
TD_DIR="$TD_DIR" WORK="$WORK" python3 - <<'PY'
import os, sys
td = os.environ["TD_DIR"]; work = os.environ["WORK"]
lines = open(os.path.join(td, "td_runtime.c")).read().splitlines()
ranges = [  # (first, last, anchor-in-first-line)
    (62, 160, "Host build: minimal ABI-compatible stand-ins"),
    (162, 298, "JNIEnv* function-table slot indices"),
    (506, 695, "TD_EVENT_REGISTRY_MAX"),
    (707, 1767, "runtime only declares them"),
    (1562, 1600, "td_log_file_init_from_context"),
    (1769, 2079, "Input pump (D-INT-26"),
    (2493, 2862, "td_on_destroy"),
    (3042, 3046, "td_make_pack"),
    (3286, 3290, "td_forwarder_handle"),
    (3640, 3786, "td_activity_finish"),
    (5848, 5965, "td_bridge_fail_handle"),
]
out = ["// extracted read-only from td_runtime.c (R5 ranges)"]
for a, b, anchor in ranges:
    if anchor not in lines[a - 1]:
        sys.exit("FAIL: td_runtime.c:%d anchor %r not found (got %r); "
                 "reference drifted, re-check ranges" % (a, anchor, lines[a - 1]))
    out.append("// ---- td_runtime.c:%d-%d" % (a, b))
    out += lines[a - 1:b]
open(os.path.join(work, "td_ref_fragment.c"), "w").write("\n".join(out) + "\n")
print("extracted %d lines" % sum(b - a + 1 for a, b, _ in ranges))
PY
cp "$TD_DIR/td_runtime.h" "$TD_DIR/td_jni_cache.h" "$WORK/"

STUB="$REPO/tools/p5-r5/libandroid_stub.c"
HARNESS="$REPO/tools/p5-r5/harness.c"
# C reference harnesses (host). -Wno-unused-variable/-function: the
# fragment carries state/helpers for other batches.
gcc -O1 -Wall -Wextra -Werror -Wno-unused-variable -Wno-unused-function \
  -DC_REF -I"$WORK" -o "$WORK/harness_ref_present" "$HARNESS" "$STUB" \
  -ldl -lpthread -Wl,--export-dynamic
gcc -O1 -Wall -Wextra -Werror -Wno-unused-variable -Wno-unused-function \
  -DC_REF -I"$WORK" -o "$WORK/harness_ref_missing" "$HARNESS" \
  -ldl -lpthread -Wl,--export-dynamic
gcc -O1 -Wall -Wextra -Werror -Wno-unused-variable -Wno-unused-function \
  -DC_REF -DSTUB_OMIT_GETY -I"$WORK" -o "$WORK/harness_ref_partial" \
  "$HARNESS" "$STUB" -ldl -lpthread -Wl,--export-dynamic
gcc -O1 -Wall -Wextra -Werror -Wno-unused-variable -Wno-unused-function \
  -DC_REF -DSTUB_OMIT_FORMAT -I"$WORK" -o "$WORK/harness_ref_noformat" \
  "$HARNESS" "$STUB" -ldl -lpthread -Wl,--export-dynamic

# .ast runtime: per-file object (symbol check) + amalgamated .so.
# R3+R4+R5 in one source (duplicate extern decls stripped), as in
# R3/R4: two .ast objects collide on __aster_string_<n> under GNU
# ld and build-obj relocations are not GNU-ld consumable.
"$ASTER" build-obj "$REPO/src/runtime/td_runtime_r5.ast" \
  -o "$WORK/td_runtime_r5.o"
REPO="$REPO" WORK="$WORK" python3 - <<'PY'
import os, re
repo, work = os.environ["REPO"], os.environ["WORK"]
parts = []
seen_fn = set()
seen_let = set()
sources = {}
defined_fn = set()
defined_let = set()
for name in ("td_runtime_common.ast", "td_runtime_r3.ast", "td_runtime_r4.ast", "td_runtime_r5.ast"):
    src = open(os.path.join(repo, "src/runtime", name)).read()
    sources[name] = src
    defined_fn |= set(re.findall(r"^fn (\w+)", src, re.M))
    defined_let |= set(re.findall(r"^(?:tls )?let (\w+)", src, re.M))
for name in ("td_runtime_common.ast", "td_runtime_r3.ast", "td_runtime_r4.ast", "td_runtime_r5.ast"):
    src = sources[name]
    kept = []
    for line in src.splitlines():
        m = re.match(r"^extern fn (\w+)", line)
        if m:
            if m.group(1) in seen_fn or m.group(1) in defined_fn:
                continue
            seen_fn.add(m.group(1))
            kept.append(line)
            continue
        m = re.match(r"^fn (\w+)", line)
        if m:
            seen_fn.add(m.group(1))
            kept.append(line)
            continue
        m = re.match(r"^extern let (\w+)", line)
        if m:
            if m.group(1) in seen_let or m.group(1) in defined_let:
                continue
            seen_let.add(m.group(1))
            kept.append(line)
            continue
        m = re.match(r"^(?:tls )?let (\w+)", line)
        if m:
            seen_let.add(m.group(1))
            kept.append(line)
            continue
        kept.append(line)
    parts.append("\n".join(kept))
open(os.path.join(work, "td_runtime_r345.ast"), "w").write(
    "\n".join(parts) + "\n")
PY
"$ASTER" build-so "$WORK/td_runtime_r345.ast" -o "$WORK/libtd_r5.so" \
  --soname libtd_r5.so
"$CROSS_GCC" -O1 -Wall -Wextra -Werror -Wno-unused-variable \
  -Wno-unused-function -DAST_BUILD -I"$WORK" \
  -o "$WORK/harness_ast" "$HARNESS" \
  -L"$WORK" -ltd_r5 -ldl -lpthread -Wl,--export-dynamic

# Stub libandroid.so variants for the probe legs.
for variant in present partial noformat; do
  mkdir -p "$WORK/$variant"
done
mkdir -p "$WORK/missing"
"$CROSS_GCC" -O1 -Wall -Wextra -Werror -shared -fPIC \
  -o "$WORK/present/libandroid.so" "$STUB"
"$CROSS_GCC" -O1 -Wall -Wextra -Werror -shared -fPIC -DSTUB_OMIT_GETY \
  -o "$WORK/partial/libandroid.so" "$STUB"
"$CROSS_GCC" -O1 -Wall -Wextra -Werror -shared -fPIC -DSTUB_OMIT_FORMAT \
  -o "$WORK/noformat/libandroid.so" "$STUB"
# aster build-so records DT_NEEDED libc.so/libdl.so (Android names);
# shadow them with glibc symlinks for qemu.
ln -sf "$QEMU_SYSROOT/lib/libc.so.6" "$WORK/libc.so"
ln -sf "$QEMU_SYSROOT/lib/libdl.so.2" "$WORK/libdl.so"

fail=0
for mode in "$@"; do
  ref_rc=0
  "$WORK/harness_ref_$mode" "$mode" >"$WORK/ref-$mode.out" \
    2>"$WORK/ref-$mode.err" || ref_rc=$?
  ast_rc=0
  LD_LIBRARY_PATH="$WORK/$mode:$WORK" "$QEMU" -L "$QEMU_SYSROOT" \
    "$WORK/harness_ast" "$mode" >"$WORK/ast-$mode.out" \
    2>"$WORK/ast-$mode.err" || ast_rc=$?
  grep -v '^qemu: uncaught target signal' "$WORK/ast-$mode.err" \
    >"$WORK/ast-$mode.err.f" || true
  mv "$WORK/ast-$mode.err.f" "$WORK/ast-$mode.err"
  lines=$(wc -l <"$WORK/ref-$mode.out")
  cases=$(grep -c '^CASE ' "$WORK/ref-$mode.out" || true)
  if [ "$ref_rc" != "$ast_rc" ]; then
    echo "FAIL $mode: exit ref=$ref_rc ast=$ast_rc"; fail=1
  elif ! diff -u "$WORK/ref-$mode.out" "$WORK/ast-$mode.out" \
      >"$WORK/$mode.diff"; then
    echo "FAIL $mode: stdout diff (first 80 lines):"
    head -80 "$WORK/$mode.diff"; fail=1
  elif ! diff -u "$WORK/ref-$mode.err" "$WORK/ast-$mode.err" \
      >"$WORK/$mode.err.diff"; then
    echo "FAIL $mode: stderr diff:"; cat "$WORK/$mode.err.diff"; fail=1
  else
    echo "PASS $mode (exit=$ref_rc, $lines transcript lines, $cases CASE lines identical)"
  fi
done
if [ -n "${P5_WORK_OUT:-}" ]; then
  cp "$WORK/td_runtime_r5.o" "$WORK/libtd_r5.so" "$P5_WORK_OUT/"
fi
exit $fail
