#!/bin/sh
# Degrade fragment pack (2026-12-19 perf-energy2): the 369
# per-class degrade fragments were one cache file each
# (~710 B payloads), so every hot build opened/read/closed
# hundreds of tiny files and cold/change stores paid a
# tmp+rename per fragment. They now live in one append-only
# pack (degrade-pack-v1.bin, versioned magic, per-entry
# payload tag verified on use, flock-serialised batched
# appends, compaction past 8 MiB). Pre-pack caches migrate:
# load falls back to the individual degrade-<key>.bin and
# appends the hit to the pack. Any pack doubt (bad magic,
# torn tail, flipped payload byte) must be a safe miss +
# recompute, never a wrong fragment. Cold/hot/change/
# serial/native packages must be byte-identical to
# --no-cache and verify-t-apk must pass. With ASTER_OLD set
# (pre-pack binary): it must produce the identical package
# and leave no pack (old-fail leg for the pack checks), and
# its per-file cache must migrate into the pack under the
# new binary.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-apk-perf-degrade-pack.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$REPO/build"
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
        "$1" build-t-apk --carrier ${6:-activity} \
        --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" $CACHEARG \
        --package com.example.slim6probe --label slim6probe \
        --so-name slim6probe $STDLIB79 "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 || { cat "$4"; fail "build $3"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }
frag_misses() { # frag_misses <log>
    sed -n 's/.*degrade cache hits=[0-9]* misses=\([0-9]*\).*/\1/p' "$1"
}
individual_fragments() { # individual_fragments <cache-dir>
    ls "$1" 2>/dev/null | grep -c '^degrade-[0-9a-f]*\.bin$' || true
}

# Cold: pack written, no individual fragment files.
build "$ASTER" "$WORK/cache" "$WORK/cold.apk" "$WORK/cold.log"
[ -f "$WORK/cache/degrade-pack-v1.bin" ] \
    || fail "cold build left no degrade pack"
head -c 23 "$WORK/cache/degrade-pack-v1.bin" \
    | grep -q '^ASTER-T-DEGRADE-PACK-1$' \
    || fail "pack magic/version line wrong"
[ "$(individual_fragments "$WORK/cache")" = 0 ] \
    || fail "cold build still wrote individual fragment files"
pass "cold writes one versioned pack, no per-fragment files"

# Hot + serial: pack-served (zero fragment misses), identical.
build "$ASTER" "$WORK/cache" "$WORK/hot.apk" "$WORK/hot.log"
[ "$(frag_misses "$WORK/hot.log")" = 0 ] \
    || fail "hot build had fragment misses: $(grep 'degrade cache' "$WORK/hot.log")"
build "$ASTER" "$WORK/cache" "$WORK/serial.apk" \
    "$WORK/serial.log" 1
build "$ASTER" no-cache "$WORK/ref.apk" "$WORK/ref.log"
for f in hot serial ref; do
    [ "$(sha "$WORK/$f.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "$f APK differs from cold APK"
done
pass "hot/serial pack-served, byte-identical to --no-cache"

# Change: partial fragment reuse through the pack.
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
# Reverting the edit must hit the original pack entries.
sed -i 's/你好，结绳？/你好，结绳！/' "$WORK/probe.t"
build "$ASTER" "$WORK/cache" "$WORK/revert.apk" \
    "$WORK/revert.log"
[ "$(sha "$WORK/revert.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "revert APK differs from cold APK"
[ "$(frag_misses "$WORK/revert.log")" = 0 ] \
    || fail "revert build had fragment misses"
pass "change/revert through pack, verify PASS"

# Corrupt pack: flipped byte + torn tail are safe misses.
python3 - "$WORK/cache/degrade-pack-v1.bin" <<'PYEOF'
import sys
path = sys.argv[1]
data = bytearray(open(path, "rb").read())
data[len(data) // 2] ^= 0xFF
open(path, "wb").write(data)
PYEOF
printf 'torn-tail-garbage' >> "$WORK/cache/degrade-pack-v1.bin"
build "$ASTER" "$WORK/cache" "$WORK/corrupt.apk" \
    "$WORK/corrupt.log"
[ "$(sha "$WORK/corrupt.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "corrupt-pack APK differs from cold APK"
build "$ASTER" "$WORK/cache" "$WORK/healed.apk" \
    "$WORK/healed.log"
[ "$(sha "$WORK/healed.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "healed-pack APK differs from cold APK"
[ "$(frag_misses "$WORK/healed.log")" = 0 ] \
    || fail "pack did not heal after corrupt entry recompute"
pass "corrupt/torn pack is a safe miss and heals"

# Unknown pack format version: safe miss, rewritten.
printf 'ASTER-T-DEGRADE-PACK-99\njunk' \
    > "$WORK/cache/degrade-pack-v1.bin"
build "$ASTER" "$WORK/cache" "$WORK/badver.apk" \
    "$WORK/badver.log"
[ "$(sha "$WORK/badver.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "bad-version-pack APK differs from cold APK"
head -c 23 "$WORK/cache/degrade-pack-v1.bin" \
    | grep -q '^ASTER-T-DEGRADE-PACK-1$' \
    || fail "bad-version pack not rewritten as v1"
pass "unknown pack version is a safe miss, rewritten as v1"

# Concurrent cold builds sharing one cache dir: appends
# serialise on the pack lock, both packages identical.
build "$ASTER" "$WORK/cache-conc" "$WORK/conc1.apk" \
    "$WORK/conc1.log" &
CONC_PID=$!
build "$ASTER" "$WORK/cache-conc" "$WORK/conc2.apk" \
    "$WORK/conc2.log"
wait $CONC_PID || fail "concurrent build 1 failed"
[ "$(sha "$WORK/conc1.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "concurrent APK 1 differs from cold APK"
[ "$(sha "$WORK/conc2.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "concurrent APK 2 differs from cold APK"
build "$ASTER" "$WORK/cache-conc" "$WORK/conc3.apk" \
    "$WORK/conc3.log"
[ "$(frag_misses "$WORK/conc3.log")" = 0 ] \
    || fail "post-concurrent hot build had fragment misses"
pass "concurrent builds share the pack safely"

# Native carrier through the same pack.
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
    # Old binary: identical package, per-file fragments, no
    # pack (the pack checks above fail on it by construction).
    build "$ASTER_OLD" "$WORK/cache-old" "$WORK/old.apk" \
        "$WORK/old.log"
    [ "$(sha "$WORK/old.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "old binary APK differs from new APK"
    [ ! -f "$WORK/cache-old/degrade-pack-v1.bin" ] \
        || fail "old binary unexpectedly wrote a pack"
    [ "$(individual_fragments "$WORK/cache-old")" -gt 100 ] \
        || fail "old cache lacks individual fragment files"
    pass "old binary: identical package, per-file cache, no pack"
fi

# Migration fallback, same binary (cache keys carry the
# compiler hash, so a pre-pack cache only ever meets the
# binary that wrote it): explode the pack back into
# individual degrade-<key>.bin files, delete the pack, and
# the next build must hit the per-file entries, re-create
# the pack by migration, and then serve from the pack alone.
cp -r "$WORK/cache" "$WORK/cache-migrate"
python3 - "$WORK/cache-migrate" <<'PYEOF'
import os, sys
cache = sys.argv[1]
data = open(os.path.join(cache, "degrade-pack-v1.bin"), "rb").read()
magic = b"ASTER-T-DEGRADE-PACK-1\n"
assert data.startswith(magic)
at = len(magic)
count = 0
while at < len(data):
    nl = data.index(b"\n", at)
    key, tag, length = data[at:nl].split(b" ")
    payload = data[nl + 1:nl + 1 + int(length)]
    assert data[nl + 1 + int(length):nl + 2 + int(length)] == b"\n"
    with open(os.path.join(
            cache, "degrade-" + key.decode() + ".bin"), "wb") as f:
        f.write(b"ASTER-T-CACHE-2\n" + tag + b"\n" + payload)
    at = nl + 2 + int(length)
    count += 1
assert count > 100, count
os.remove(os.path.join(cache, "degrade-pack-v1.bin"))
PYEOF
build "$ASTER" "$WORK/cache-migrate" "$WORK/migrated.apk" \
    "$WORK/migrated.log"
[ "$(sha "$WORK/migrated.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "migrated APK differs from cold APK"
[ "$(frag_misses "$WORK/migrated.log")" = 0 ] \
    || fail "per-file fallback had fragment misses"
[ -f "$WORK/cache-migrate/degrade-pack-v1.bin" ] \
    || fail "migration left no pack"
ls "$WORK/cache-migrate" | grep '^degrade-[0-9a-f]*\.bin$' \
    | while read -r f; do rm -f "$WORK/cache-migrate/$f"; done
build "$ASTER" "$WORK/cache-migrate" "$WORK/packonly.apk" \
    "$WORK/packonly.log"
[ "$(sha "$WORK/packonly.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "pack-only APK differs from cold APK"
[ "$(frag_misses "$WORK/packonly.log")" = 0 ] \
    || fail "pack-only build had fragment misses"
pass "per-file cache migrates into pack; pack alone then serves hot"

if [ -n "${ASTER_OLD:-}" ]; then
    true
else
    echo "SKIP: ASTER_OLD unset, old/migration legs skipped"
fi
echo "all PASS"
