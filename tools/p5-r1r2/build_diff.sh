#!/bin/sh
# build_diff.sh <tmpdir> — build both differential binaries (C
# reference extraction + .ast runtime) and the stub liblog.
# Sourced by tools/check-p5-r1.sh and tools/check-p5-r2.sh; sets
# AST_BIN, REF_BIN, REF_ANDROID_BIN, STUB_DIR, QEMU_RUN.
# Env: ASTER (compiler binary; built -O1 under flock when unset),
# TD_RUNTIME_DIR (TieDirect runtime dir, read-only reference),
# QEMU (default /usr/bin/qemu-aarch64 — never the cross stub),
# CROSS_CC (default aarch64-linux-gnu-gcc).
set -eu
TMP=${TMP:-${1:-}}
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
[ -f "$ROOT/src/runtime/td_runtime_r1.ast" ] || ROOT=$(dirname -- "$ROOT")
TD_RUNTIME_DIR=${TD_RUNTIME_DIR:-"$HOME/workspace/projects/TieDirect/src/runtime"}
QEMU=${QEMU:-/usr/bin/qemu-aarch64}
CROSS_CC=${CROSS_CC:-aarch64-linux-gnu-gcc}
CROSS_OBJCOPY=${CROSS_OBJCOPY:-aarch64-linux-gnu-objcopy}
export TZ=Asia/Shanghai

if [ -z "${ASTER:-}" ]; then
    ASTER="$TMP/aster"
    echo "[build] aster compiler (-O1, flock-serialized)"
    (cd "$ROOT" && flock /tmp/aster-build.lock g++ -std=c++17 -O1 \
        -Wall -Wextra -Wpedantic -Werror -Isrc \
        src/aster.cpp src/common/common.cpp src/common/ast.cpp \
        src/lexer/cn_lexer.cpp src/parser/cn_parser.cpp \
        src/parser/cn_formatter.cpp src/sema/sema.cpp \
        src/backend-aarch64/linker.cpp src/packaging/packaging.cpp \
        src/cli/cli.cpp src/ir/ir.cpp src/ir/t_lowering.cpp \
        src/parser/t_frontend/t_lexer.cpp \
        src/parser/t_frontend/t_code_a.cpp \
        src/parser/t_frontend/t_parser.cpp \
        src/parser/t_frontend/t_frontend.cpp \
        src/backend-dex/dex_emit.cpp src/backend-dex/multidex.cpp \
        src/backend-dex/carrier.cpp src/backend-dex/peer.cpp src/backend-dex/tj_lower.cpp src/parser/java_frontend/java_frontend.cpp src/backend-dex/java_compile.cpp src/binding/zip_reader.cpp \
        src/binding/class_file.cpp src/binding/archive.cpp \
        src/binding/binding_table.cpp src/binding/d8_convert.cpp \
        src/binding/sha256.cpp src/manifest/xml.cpp \
        src/manifest/axml.cpp src/manifest/manifest.cpp \
        src/manifest/aar_manifest.cpp src/verify/apk_dex_verify.cpp \
        -o "$ASTER")
fi

CFLAGS="-O1 -Wall -Wextra -Wpedantic -Werror"
echo "[build] C reference (verbatim extraction, host + Android)"
sh "$ROOT/tools/p5-r1r2/make_ref.sh" "$TD_RUNTIME_DIR/td_runtime.c" \
    "$TMP/ref.c"
$CROSS_CC $CFLAGS -I"$TD_RUNTIME_DIR" -c "$TMP/ref.c" -o "$TMP/ref.o"
mkdir -p "$TMP/jni"
printf 'typedef int jint;\ntypedef struct JavaVM JavaVM;\n' \
    > "$TMP/jni/jni.h"
$CROSS_CC $CFLAGS -D__ANDROID__ -I"$TMP/jni" -I"$TD_RUNTIME_DIR" \
    -c "$TMP/ref.c" -o "$TMP/ref-android.o"

echo "[build] .ast runtime objects"
"$ASTER" build-obj "$ROOT/src/runtime/td_runtime_r1.ast" \
    -o "$TMP/r1.o" >/dev/null
"$ASTER" build-obj "$ROOT/src/runtime/td_runtime_r2.ast" \
    -o "$TMP/r2.o" >/dev/null
"$ASTER" build-obj "$ROOT/src/runtime/td_runtime_common.ast" \
    -o "$TMP/common.o" >/dev/null
# Aster's own linker renames __aster_string_* per input object;
# a gcc link needs them localized instead (harness-only step).
for o in r1 r2 common; do
    nm "$TMP/$o.o" | awk '$2=="D"||$2=="R"||$2=="B"{print $3}' \
        | grep '^__aster_string_' > "$TMP/$o.strsyms" || true
    $CROSS_OBJCOPY --localize-symbols="$TMP/$o.strsyms" \
        "$TMP/$o.o" "$TMP/$o-loc.o"
done

echo "[build] stub liblog + differential binaries"
STUB_DIR="$TMP/stub"
mkdir -p "$STUB_DIR"
$CROSS_CC $CFLAGS -fPIC -shared "$ROOT/tools/p5-r1r2/stub_liblog.c" \
    -o "$STUB_DIR/liblog.so"
# -no-pie: .ast non-PIC objects address extern data (stdout/stderr)
# directly. -rdynamic: the .ast string-table probe dlsym()s
# __td_string_table from the main program.
$CROSS_CC -no-pie -rdynamic $CFLAGS \
    "$ROOT/tools/p5-r1r2/diff_main.c" "$TMP/r1-loc.o" "$TMP/r2-loc.o" \
    "$TMP/common-loc.o" -o "$TMP/ast-bin" -lpthread -ldl
AST_BIN="$TMP/ast-bin"
$CROSS_CC -no-pie -rdynamic $CFLAGS \
    "$ROOT/tools/p5-r1r2/diff_main.c" "$TMP/ref.o" \
    -o "$TMP/ref-bin" -lpthread -ldl
REF_BIN="$TMP/ref-bin"
$CROSS_CC -no-pie -rdynamic $CFLAGS \
    "$ROOT/tools/p5-r1r2/diff_main.c" "$TMP/ref-android.o" \
    -o "$TMP/ref-android-bin" -L"$STUB_DIR" -llog \
    -Wl,-rpath,"$STUB_DIR" -lpthread -ldl
REF_ANDROID_BIN="$TMP/ref-android-bin"

# Variant binaries for the string-table absence shapes.
for v in TD_NO_STRTAB TD_NO_STRTAB_COUNT; do
    $CROSS_CC -no-pie -rdynamic $CFLAGS -D$v \
        "$ROOT/tools/p5-r1r2/diff_main.c" "$TMP/r1-loc.o" \
        "$TMP/r2-loc.o" "$TMP/common-loc.o" -o "$TMP/ast-$v" -lpthread -ldl
    $CROSS_CC -no-pie -rdynamic $CFLAGS -D$v \
        "$ROOT/tools/p5-r1r2/diff_main.c" "$TMP/ref.o" \
        -o "$TMP/ref-$v" -lpthread -ldl
done

QEMU_RUN="$QEMU -L /usr/aarch64-linux-gnu"
