#!/bin/sh
# P5 R3/R4 differential runner: C reference (host gcc, extracted
# td_runtime.c fragment, read-only) vs .ast runtime (aarch64 .so
# linked into the same harness, qemu-aarch64). Same input sequence;
# stdout+stderr+exit code must match exactly per mode.
# Usage: run-differential.sh <mode> [mode...]
# Env: ASTER (compiler binary), TD_RUNTIME_DIR (C reference dir),
#      KEEP_WORK=1 to keep the temp dir.
#
# Why a .so: aster build-obj objects carry a custom relocation type
# (0x1000) GNU ld cannot consume, and two .ast objects collide on
# __aster_string_<n> under GNU ld; so R3+R4 are amalgamated into one
# source (duplicate extern decls stripped) and built with build-so.
# The harness executable provides the cross-batch stubs and the
# backend cache slots the .so imports (--export-dynamic).
set -eu
REPO=$(cd "$(dirname "$0")/../.." && pwd)
ASTER=${ASTER:-$REPO/build/aster}
TD_DIR=${TD_RUNTIME_DIR:-$HOME/workspace/projects/TieDirect/src/runtime}
WORK=$(mktemp -d /tmp/p5-r34-diff.XXXXXX)
if [ -z "${KEEP_WORK:-}" ]; then trap 'rm -rf "$WORK"' EXIT; fi
echo "work: $WORK"

if [ ! -x "$ASTER" ]; then
  echo "building aster (-O1, flock)..."
  mkdir -p "$REPO/build"
  flock /tmp/aster-build.lock g++ -O1 -std=c++17 -Wall -Wextra \
    -Wpedantic -Werror -I"$REPO/src" -o "$ASTER" \
    "$REPO"/src/aster.cpp "$REPO"/src/common/common.cpp \
    "$REPO"/src/common/ast.cpp "$REPO"/src/lexer/cn_lexer.cpp \
    "$REPO"/src/parser/cn_parser.cpp "$REPO"/src/parser/cn_formatter.cpp \
    "$REPO"/src/sema/sema.cpp "$REPO"/src/backend-aarch64/linker.cpp \
    "$REPO"/src/packaging/packaging.cpp "$REPO"/src/cli/cli.cpp \
    "$REPO"/src/ir/ir.cpp "$REPO"/src/ir/t_lowering.cpp \
    "$REPO"/src/parser/t_frontend/t_lexer.cpp \
    "$REPO"/src/parser/t_frontend/t_code_a.cpp \
    "$REPO"/src/parser/t_frontend/t_parser.cpp \
    "$REPO"/src/parser/t_frontend/t_frontend.cpp \
    "$REPO"/src/backend-dex/dex_emit.cpp \
    "$REPO"/src/backend-dex/multidex.cpp \
    "$REPO"/src/backend-dex/carrier.cpp "$REPO"/src/backend-dex/peer.cpp "$REPO"/src/backend-dex/tj_lower.cpp \
    "$REPO"/src/parser/java_frontend/java_frontend.cpp \
    "$REPO"/src/backend-dex/java_compile.cpp \
    "$REPO"/src/binding/zip_reader.cpp "$REPO"/src/binding/class_file.cpp \
    "$REPO"/src/binding/archive.cpp "$REPO"/src/binding/binding_table.cpp \
    "$REPO"/src/binding/d8_convert.cpp "$REPO"/src/binding/sha256.cpp \
    "$REPO"/src/manifest/xml.cpp "$REPO"/src/manifest/axml.cpp \
    "$REPO"/src/manifest/manifest.cpp "$REPO"/src/manifest/aar_manifest.cpp \
    "$REPO"/src/verify/apk_dex_verify.cpp
fi
if [ ! -f "$TD_DIR/td_runtime.c" ]; then
  echo "FAIL: C reference not found at $TD_DIR/td_runtime.c" >&2
  exit 1
fi
# Cross toolchain: system install preferred; ~/workspace/cross is the
# surviving extraction (its qemu-* are zero-byte stubs -- never use).
CROSS_GCC=aarch64-linux-gnu-gcc
CROSS_SYSROOT=
QEMU_SYSROOT=/usr/aarch64-linux-gnu
if ! command -v aarch64-linux-gnu-gcc >/dev/null 2>&1; then
  CROSS_GCC=$HOME/workspace/cross/usr/bin/aarch64-linux-gnu-gcc
  CROSS_SYSROOT=--sysroot=$HOME/workspace/cross
  QEMU_SYSROOT=$HOME/workspace/cross/usr/aarch64-linux-gnu
  LD_LIBRARY_PATH=$HOME/workspace/cross/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
  export LD_LIBRARY_PATH
fi
QEMU=/usr/bin/qemu-aarch64
if [ ! -x "$QEMU" ]; then
  echo "FAIL: $QEMU missing (qemu-user not installed; see AGENTS.md" >&2
  echo "environment-survival reinstall list)" >&2
  exit 1
fi

# Extract the R3/R4 ranges from the C reference (never modified).
# Anchors guard against line drift silently extracting the wrong code.
TD_DIR="$TD_DIR" WORK="$WORK" python3 - <<'PY'
import os, sys
td = os.environ["TD_DIR"]; work = os.environ["WORK"]
lines = open(os.path.join(td, "td_runtime.c")).read().splitlines()
ranges = [  # (first, last, anchor-in-first-line)
    (162, 284, "JNIEnv* function-table slot indices"),
    (506, 695, "TD_EVENT_REGISTRY_MAX"),
    (707, 1767, "runtime only declares them"),
    (4360, 4376, "td_jni_read_static_int"),
    (5017, 5061, "td_jni_load_app_class"),
]
out = ["// extracted read-only from td_runtime.c (R3/R4 ranges)"]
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

# C reference harness (host). -Wno-unused-variable: the fragment
# carries two once-guards for other batches (carrier/JS).
gcc -O1 -Wall -Wextra -Werror -Wno-unused-variable -DC_REF -I"$WORK" \
  -o "$WORK/harness_ref" "$REPO/tools/p5-r34/harness.c"

# .ast runtime: per-file objects (symbol check) + amalgamated .so.
"$ASTER" build-obj "$REPO/src/runtime/td_runtime_r3.ast" -o "$WORK/td_runtime_r3.o"
"$ASTER" build-obj "$REPO/src/runtime/td_runtime_r4.ast" -o "$WORK/td_runtime_r4.o"
"$ASTER" build-obj "$REPO/src/runtime/td_runtime_common.ast" -o "$WORK/td_runtime_common.o"
REPO="$REPO" WORK="$WORK" python3 - <<'PY'
import os, re
repo, work = os.environ["REPO"], os.environ["WORK"]
names = ("td_runtime_common.ast", "td_runtime_r3.ast", "td_runtime_r4.ast")
sources = {n: open(os.path.join(repo, "src/runtime", n)).read() for n in names}
defined_fn = set()
defined_let = set()
for src in sources.values():
    defined_fn |= set(re.findall(r"^fn (\w+)", src, re.M))
    defined_let |= set(re.findall(r"^(?:tls )?let (\w+)", src, re.M))
parts, seen_fn, seen_let = [], set(), set()
for name in names:
    kept = []
    for line in sources[name].splitlines():
        m = re.match(r"^extern fn (\w+)", line)
        if m:
            if m.group(1) in seen_fn or m.group(1) in defined_fn:
                continue
            seen_fn.add(m.group(1)); kept.append(line); continue
        m = re.match(r"^extern let (\w+)", line)
        if m:
            if m.group(1) in seen_let or m.group(1) in defined_let:
                continue
            seen_let.add(m.group(1)); kept.append(line); continue
        kept.append(line)
    parts.append("\n".join(kept))
open(os.path.join(work, "td_runtime_r34.ast"), "w").write(
    "\n".join(parts) + "\n")
PY
"$ASTER" build-so "$WORK/td_runtime_r34.ast" -o "$WORK/libtd_r34.so" \
  --soname libtd_r34.so
# shellcheck disable=SC2086
"$CROSS_GCC" $CROSS_SYSROOT -O1 -Wall -Wextra -Werror -DAST_BUILD \
  -I"$WORK" -o "$WORK/harness_ast" "$REPO/tools/p5-r34/harness.c" \
  -L"$WORK" -ltd_r34 -Wl,--export-dynamic

# aster build-so records DT_NEEDED libc.so (Android name); glibc's
# /lib/libc.so is a linker script, so shadow it with a symlink.
ln -sf "$QEMU_SYSROOT/lib/libc.so.6" "$WORK/libc.so"

fail=0
for mode in "$@"; do
  ref_rc=0; "$WORK/harness_ref" "$mode" >"$WORK/ref-$mode.out" 2>"$WORK/ref-$mode.err" || ref_rc=$?
  ast_rc=0; LD_LIBRARY_PATH="$WORK" "$QEMU" -L "$QEMU_SYSROOT" \
    "$WORK/harness_ast" "$mode" >"$WORK/ast-$mode.out" 2>"$WORK/ast-$mode.err" || ast_rc=$?
  # qemu adds its own signal line on abort; not program output.
  grep -v '^qemu: uncaught target signal' "$WORK/ast-$mode.err" >"$WORK/ast-$mode.err.f" || true
  mv "$WORK/ast-$mode.err.f" "$WORK/ast-$mode.err"
  lines=$(wc -l <"$WORK/ref-$mode.out")
  if [ "$ref_rc" != "$ast_rc" ]; then
    echo "FAIL $mode: exit ref=$ref_rc ast=$ast_rc"; fail=1
  elif ! diff -u "$WORK/ref-$mode.out" "$WORK/ast-$mode.out" >"$WORK/$mode.diff"; then
    echo "FAIL $mode: stdout diff (first 60 lines):"; head -60 "$WORK/$mode.diff"; fail=1
  elif ! diff -u "$WORK/ref-$mode.err" "$WORK/ast-$mode.err" >"$WORK/$mode.err.diff"; then
    echo "FAIL $mode: stderr diff:"; cat "$WORK/$mode.err.diff"; fail=1
  else
    echo "PASS $mode (exit=$ref_rc, $lines transcript lines identical)"
  fi
done
if [ -n "${P5_WORK_OUT:-}" ]; then cp "$WORK"/td_runtime_r3.o "$WORK"/td_runtime_r4.o "$WORK"/td_runtime_common.o "$WORK"/libtd_r34.so "$P5_WORK_OUT/"; fi
exit $fail
