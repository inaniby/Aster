#!/bin/sh
# Compile-energy round 7, archive/bootstrap/degrade
# line (2026-12-20): output must not move.
#
#   * ClassFile origin/archivePath were a long string
#     copy per class (~8k classes): archivePath is one
#     shared allocation per archive, origin is a
#     shared "<archive>" prefix with the entry name
#     reconstructed from binaryName for diagnostics
#     (full text kept when the entry is not the binary
#     name). The shell payload stores the prefix table
#     once per archive instead of ~100 bytes of origin
#     per class. sha256 is a fixed 32-byte array +
#     presence flag instead of a heap string.
#   * Cache payload load reuses a thread-local scratch
#     buffer instead of mmap + zero-fill + munmap per
#     multi-MB payload.
#   * CacheHasher: four independent lanes
#     (xxhash64 accumulator shape) instead of two
#     latency-bound chains; all lanes merge into both
#     output halves.
#   * Degrade fragment keys stream length-prefixed
#     parts into the hasher instead of concatenating
#     a material string (incl. synthetic javaText) per
#     class; occurrence/last-index are view-keyed flat
#     tables.
#   * Bootstrap function-name membership answers from
#     the snapshot byName table instead of building a
#     ~35k-entry set per build; the one-shot snapshot
#     parse skips the resident-only shape fingerprint.
#
# None of it may change the package: cold, hot,
# serial, --no-cache, string-edit and native-carrier
# builds must be byte-identical; deleting the D8
# entry (bodies materialise) and corrupting a body
# entry with D8 gone (archive re-read fallback) must
# reproduce the identical package; corrupt shell /
# truncated bootstrap entries recompute identically;
# a missing wildcard package still errors; verify
# passes. With ASTER_OLD set, the old binary must
# produce identical packages/dumps and its archive
# shells must be larger (old-fail leg).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-perf-energy7-archive.XXXXXX")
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
build() { # build <bin> <cache-dir|no-cache> <out.apk> <log> [jobs] [carrier]
    if [ "$2" = no-cache ]; then CACHEARG=--no-cache;
    else CACHEARG="--cache-dir $2"; fi
    env ASTER_T_JOBS=${5:-4} ASTER_KEY_DIR="$WORK/keys" \
        ASTER_P7_DUMP_BOOTSTRAP="$WORK/bootstrap-$4.dump" \
        ASTER_P7_DUMP_REGISTER="$WORK/register-$4.dump" \
        "$1" build-t-apk --carrier ${6:-activity} \
        --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" $CACHEARG \
        --package com.example.slim6probe --label slim6probe \
        --so-name slim6probe $STDLIB79 "$WORK/probe.t" \
        -o "$3" > "$WORK/$4" 2>&1 || { cat "$WORK/$4"; fail "build $3"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }

build "$ASTER" "$WORK/cache" "$WORK/cold.apk" cold.log
build "$ASTER" "$WORK/cache" "$WORK/hot.apk" hot.log
build "$ASTER" "$WORK/cache" "$WORK/serial.apk" serial.log 1
build "$ASTER" no-cache "$WORK/ref.apk" ref.log
for f in hot serial ref; do
    [ "$(sha "$WORK/$f.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "$f APK differs from cold APK"
done
pass "cold/hot/serial/--no-cache byte-identical"

# Corrupt payload leg: flip one byte inside the largest
# archive shell entry. The integrity tag must reject it,
# the unit recomputes, and the package is unchanged;
# the following hot build hits the rewritten entry.
python3 - "$WORK/cache" <<'PYEOF'
import glob, os, sys
files = [f for f in glob.glob(sys.argv[1] + "/archive-*.bin")
         if "/archive-body-" not in f]
path = max(files, key=os.path.getsize)
data = bytearray(open(path, "rb").read())
data[len(data) // 2] ^= 0xFF
open(path, "wb").write(data)
# Truncate the bootstrap entry to half its size.
boot = glob.glob(sys.argv[1] + "/bootstrap-*.bin")
if boot:
    path = max(boot, key=os.path.getsize)
    data = open(path, "rb").read()
    open(path, "wb").write(data[:len(data) // 2])
PYEOF
build "$ASTER" "$WORK/cache" "$WORK/corrupt.apk" corrupt.log
[ "$(sha "$WORK/corrupt.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "corrupt-entry APK differs from cold APK"
build "$ASTER" "$WORK/cache" "$WORK/corrupt2.apk" corrupt2.log
[ "$(sha "$WORK/corrupt2.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "post-corrupt APK differs from cold APK"
pass "corrupt archive + truncated bootstrap entries recompute, package unchanged"

# Body-materialise leg: drop the D8 entries so the next
# build misses D8 and materialises the lazy bodies
# (restoring the D8-only fields moved out of the
# shell); the converted package must not move.
rm -f "$WORK"/cache/d8-*.bin
build "$ASTER" "$WORK/cache" "$WORK/body.apk" body.log
[ "$(sha "$WORK/body.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "body-materialise APK differs from cold APK"
pass "D8-miss body materialise byte-identical"

# Corrupt-body leg: flip a byte in the largest body
# entry and drop D8 again; the integrity tag rejects
# the body, the archive is re-read from source, and
# the package is unchanged.
python3 - "$WORK/cache" <<'PYEOF'
import glob, os, sys
files = glob.glob(sys.argv[1] + "/archive-body-*.bin")
path = max(files, key=os.path.getsize)
data = bytearray(open(path, "rb").read())
data[len(data) // 2] ^= 0xFF
open(path, "wb").write(data)
PYEOF
rm -f "$WORK"/cache/d8-*.bin
build "$ASTER" "$WORK/cache" "$WORK/body-corrupt.apk" body-corrupt.log
[ "$(sha "$WORK/body-corrupt.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "corrupt-body APK differs from cold APK"
grep -q "body entry invalid" "$WORK/body-corrupt.log" \
    || { cat "$WORK/body-corrupt.log"; fail "corrupt body did not take re-read fallback"; }
pass "corrupt body entry re-reads archive, package unchanged"

# Wildcard validation still fails closed: a wildcard
# import of a package no archive provides must error
# naming the import (the single-pass probe must not
# turn a miss into a pass).
printf '@导入Java("no.such.pkg.*")\n类 启动窗口 : 窗口\n\t事件 启动窗口:创建完毕()\n\t\t弹出提示([[你好，结绳！]], 真)\n\t结束 事件\n结束 类\n' \
    > "$WORK/probe-wild.t"
if env ASTER_T_JOBS=4 ASTER_KEY_DIR="$WORK/keys" \
    "$ASTER" build-t-apk --carrier activity \
    --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" \
    --cache-dir "$WORK/cache" \
    --package com.example.slim6probe --label slim6probe \
    --so-name slim6probe $STDLIB79 "$WORK/probe-wild.t" \
    -o "$WORK/wild.apk" > "$WORK/wild.log" 2>&1; then
    fail "missing wildcard package build unexpectedly succeeded"
fi
grep -q "no.such.pkg" "$WORK/wild.log" \
    || { cat "$WORK/wild.log"; fail "wildcard error does not name the import"; }
pass "missing wildcard package still fails closed"

sed -i 's/你好，结绳！/你好，结绳？/' "$WORK/probe.t"
build "$ASTER" "$WORK/cache" "$WORK/change.apk" change.log
build "$ASTER" no-cache "$WORK/change-ref.apk" change-ref.log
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
    native1.log 4 native
build "$ASTER" "$WORK/cache" "$WORK/native2.apk" \
    native2.log 4 native
[ "$(sha "$WORK/native2.apk")" = "$(sha "$WORK/native1.apk")" ] \
    || fail "native hot APK differs from native cold APK"
"$ASTER" verify-t-apk "$WORK/native2.apk" \
    > "$WORK/verify-native.log" 2>&1 \
    || { cat "$WORK/verify-native.log"; fail "verify-t-apk native APK"; }
pass "native carrier byte-identical, verify PASS"

if [ -n "${ASTER_OLD:-}" ]; then
    # Native leg first: native1.apk above was built from
    # the edited probe, old.apk must match cold.apk
    # (original probe).
    build "$ASTER_OLD" "$WORK/cache-old" \
        "$WORK/old-native.apk" old-native.log 4 native
    [ "$(sha "$WORK/old-native.apk")" = \
      "$(sha "$WORK/native1.apk")" ] \
        || fail "old native APK differs from new APK"
    sed -i 's/你好，结绳？/你好，结绳！/' "$WORK/probe.t"
    build "$ASTER_OLD" "$WORK/cache-old" "$WORK/old.apk" old.log
    [ "$(sha "$WORK/old.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "old binary APK differs from new APK"
    # Amalgamated bootstrap/register sources byte-identical.
    cmp "$WORK/bootstrap-old.log.dump" \
        "$WORK/bootstrap-cold.log.dump" \
        || fail "bootstrap source dump differs old vs new"
    cmp "$WORK/register-old.log.dump" \
        "$WORK/register-cold.log.dump" \
        || fail "register source dump differs old vs new"
    # Old-fail leg: old archive shells still carry a
    # full origin string per class, so they are
    # strictly larger in total than the new shells.
    python3 - "$WORK/cache" "$WORK/cache-old" <<'PYEOF'
import glob, os, sys
def total(d):
    return sum(os.path.getsize(f)
               for f in glob.glob(d + "/archive-*.bin")
               if "/archive-body-" not in f)
new, old = total(sys.argv[1]), total(sys.argv[2])
print(f"archive shell bytes new={new} old={old}")
sys.exit(0 if new < old else 1)
PYEOF
    pass "old binary packages + source dumps byte-identical, shells larger (equivalence + old-fail)"
else
    echo "SKIP: ASTER_OLD unset, equivalence leg skipped"
fi
echo "all PASS"
