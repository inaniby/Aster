#!/bin/sh
# Compile-energy round 3 (2026-12-19): profile-led, output
# must not move. A sampling profile of the 79-library
# template (cold CPU ~3.9 s, hot ~1.5 s, change ~1.6 s)
# put the remaining waste in five places, all fixed
# without changing any emitted byte:
#
#   * @code collection copied every token of every @code
#     block / code line / inline code expression (two
#     strings per token) into a slice vector for the
#     scheme-A parser, and the Java frontend copied the
#     rest of the unit the same way. The parser only reads
#     the slice, so it now takes a token range view; the
#     vector entry points forward. diagnose-t over the
#     basic library: CPU pair-diff median -22 ms.
#   * Packaging SHA-256 was a scalar copy: every
#     package-cache payload tag and entry digest on
#     cold/change builds hashed at ~150 MB/s while the
#     binding module already had SHA-NI dispatch. The
#     compression is now shared (sha256Compress);
#     ASTER_SHA256_SCALAR=1 still forces scalar and must
#     produce the identical package (checked below).
#   * Deflate match measurement compared byte by byte;
#     it now compares a word at a time inside maxLen
#     (same measured length, same stream).
#   * Binding inflate copied overlapping matches with one
#     memmove per `distance` bytes (a distance-1 run of
#     258 was 258 one-byte memmoves); distance 1 is a
#     memset, short matches copy inline, longer ones
#     store a word at a time (period pattern expanded
#     per phase for distance < 8).
#   * Class-file parse copy-assigned a Constant into
#     every constant-pool slot (assign(cpCount,
#     Constant{})) and grew exception/line/annotation
#     vectors without reserve; the modified-UTF-8 ASCII
#     scan is word-at-a-time.
#   * Packaging CRC32 was byte-at-a-time; slicing-by-8,
#     same construction as the binding zip reader.
#
# None of it may change the package: cold, hot, serial,
# --no-cache, string-edit, native-carrier and
# ASTER_SHA256_SCALAR=1 builds must be byte-identical,
# diagnose-t over the basic library must pass, and
# verify-t-apk must pass. With ASTER_OLD set, the old
# binary must produce the identical package
# (equivalence leg).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-perf-energy3.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
if [ ! -x "$ASTER" ]; then
    echo "FAIL: $ASTER missing (build the aster target first)" >&2
    exit 1
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

printf '类 启动窗口 : 窗口\n\t事件 启动窗口:创建完毕()\n\t\t弹出提示([[你好，结绳！]], 真)\n\t结束 事件\n结束 类\n' \
    > "$WORK/probe.t"
mkdir -p "$WORK/keys"
STDLIB79=$(find "$REPO/stdlib-t" -name '*.t' | sort)
build() { # build <bin> <cache-dir|no-cache> <out.apk> <log> [jobs] [carrier] [extra-env]
    if [ "$2" = no-cache ]; then CACHEARG=--no-cache;
    else CACHEARG="--cache-dir $2"; fi
    env ASTER_T_JOBS=${5:-4} ASTER_KEY_DIR="$WORK/keys" ${7:-} \
        "$1" build-t-apk --carrier ${6:-activity} \
        --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" $CACHEARG \
        --package com.example.slim6probe --label slim6probe \
        --so-name slim6probe $STDLIB79 "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 || { cat "$4"; fail "build $3"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }

# The @code-heavy basic library parses exactly as before
# (the token-slice view change is in this path).
"$ASTER" diagnose-t $STDLIB79 "$WORK/probe.t" \
    > "$WORK/diagnose.log" 2>&1 \
    || { cat "$WORK/diagnose.log"; fail "diagnose-t basic library"; }
grep -q "^FAIL" "$WORK/diagnose.log" \
    && fail "diagnose-t reported FAIL"
pass "diagnose-t parses 79 basic-library files + probe"

build "$ASTER" "$WORK/cache" "$WORK/cold.apk" "$WORK/cold.log"
build "$ASTER" "$WORK/cache" "$WORK/hot.apk" "$WORK/hot.log"
build "$ASTER" "$WORK/cache" "$WORK/serial.apk" \
    "$WORK/serial.log" 1
build "$ASTER" no-cache "$WORK/ref.apk" "$WORK/ref.log"
for f in hot serial ref; do
    [ "$(sha "$WORK/$f.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "$f APK differs from cold APK"
done
pass "cold/hot/serial/--no-cache byte-identical"

# Scalar SHA-256 (packaging + binding) must produce the
# identical package as the SHA-NI dispatch.
build "$ASTER" "$WORK/cache-scalar" "$WORK/scalar.apk" \
    "$WORK/scalar.log" 4 activity "ASTER_SHA256_SCALAR=1"
[ "$(sha "$WORK/scalar.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "ASTER_SHA256_SCALAR=1 APK differs from cold APK"
pass "scalar SHA-256 byte-identical to SHA-NI dispatch"

sed -i 's/你好，结绳！/你好，结绳？/' "$WORK/probe.t"
build "$ASTER" "$WORK/cache" "$WORK/change.apk" \
    "$WORK/change.log"
build "$ASTER" no-cache "$WORK/change-ref.apk" \
    "$WORK/change-ref.log"
[ "$(sha "$WORK/change.apk")" = \
  "$(sha "$WORK/change-ref.apk")" ] \
    || fail "change APK differs from --no-cache APK"
[ "$(sha "$WORK/change.apk")" != "$(sha "$WORK/cold.apk")" ] \
    || fail "change APK identical to cold APK (edit lost)"
"$ASTER" verify-t-apk "$WORK/change.apk" \
    > "$WORK/verify.log" 2>&1 \
    || { cat "$WORK/verify.log"; fail "verify-t-apk change APK"; }
pass "change byte-identical to --no-cache, verify PASS"

build "$ASTER" "$WORK/cache" "$WORK/native1.apk" \
    "$WORK/native1.log" 4 native
build "$ASTER" "$WORK/cache" "$WORK/native2.apk" \
    "$WORK/native2.log" 4 native
[ "$(sha "$WORK/native2.apk")" = "$(sha "$WORK/native1.apk")" ] \
    || fail "native hot APK differs from native cold APK"
"$ASTER" verify-t-apk "$WORK/native2.apk" \
    > "$WORK/verify-native.log" 2>&1 \
    || { cat "$WORK/verify-native.log"; fail "verify-t-apk native APK"; }
pass "native carrier byte-identical, verify PASS"

if [ -n "${ASTER_OLD:-}" ]; then
    # Native leg first: native1.apk was built from the
    # edited probe, so the old binary must see the same
    # probe before it is reverted for the activity leg.
    build "$ASTER_OLD" "$WORK/cache-old" "$WORK/old-native.apk" \
        "$WORK/old-native.log" 4 native
    [ "$(sha "$WORK/old-native.apk")" = \
      "$(sha "$WORK/native1.apk")" ] \
        || fail "old native APK differs from new APK"
    sed -i 's/你好，结绳？/你好，结绳！/' "$WORK/probe.t"
    build "$ASTER_OLD" "$WORK/cache-old" "$WORK/old.apk" \
        "$WORK/old.log"
    [ "$(sha "$WORK/old.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "old binary APK differs from new APK"
    pass "old binary packages byte-identical (equivalence)"
else
    echo "SKIP: ASTER_OLD unset, equivalence leg skipped"
fi
echo "all PASS"
