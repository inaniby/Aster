#!/bin/sh
# Compile-energy round 4, archive/bootstrap/extra-java
# line (2026-12-19): profile-led, output must not move.
# A one-shot hot build of the 79-library template spent
# its archive/bootstrap/extra-java CPU in five places,
# all fixed without changing any emitted byte:
#
#   * Input hashing: every one-shot build re-read and
#     re-hashed android.jar (27.8 MB), every dependency
#     archive and the compiler binary itself just to
#     form cache keys. A stat-validated disk hash memo
#     (hash-memo-v1.bin in the cache dir, same size +
#     mtime sec/nsec + inode identity the resident
#     daemon already trusts) now supplies those hashes;
#     any doubt re-hashes exactly as before, and payload
#     integrity tags are still verified on every load.
#   * CacheReader intern table held a copied string per
#     distinct interned name; it now holds views into
#     the payload (which outlives every reader).
#   * BindingTable::byName_ was an unordered_map that
#     allocated a node and copied the binary name for
#     each of the ~8k archive classes per build; it is
#     now a flat open-addressing table keyed by views
#     into the classes themselves.
#   * The archive stage deep-copied every dependency
#     metadata shell (payload bytes included) into a
#     second vector the binding table already kept;
#     manifest/AAR/service passes now read the
#     dependency prefix of table.archives().
#   * extra-java validation re-resolved every repeated
#     @指代类/@导入Java target (binary-form allocation +
#     $-join table probes); resolutions are memoised.
#   * bootstrapFnNames allocated + copied every
#     bootstrap function name (~35k) per build; it now
#     holds views into the snapshot payload (ownership
#     moved into a holder) or a concatenated name blob
#     on a cold build.
#
# None of it may change the package: cold, hot, serial,
# --no-cache, string-edit and native-carrier builds must
# be byte-identical, a corrupt hash memo must be ignored,
# a same-size edited dependency must miss the archive
# cache (memo must not serve a stale hash), an
# mtime-only touch must hit again, and verify-t-apk must
# pass. With ASTER_OLD set, the old binary must produce
# the identical package (equivalence leg) and must not
# write a hash memo (old-fail leg: the feature is new).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-perf-energy4-archive.XXXXXX")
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
        "$1" build-t-apk --carrier ${6:-activity} \
        --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" $CACHEARG \
        --package com.example.slim6probe --label slim6probe \
        --so-name slim6probe $STDLIB79 "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 || { cat "$4"; fail "build $3"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }

build "$ASTER" "$WORK/cache" "$WORK/cold.apk" "$WORK/cold.log"
[ -f "$WORK/cache/hash-memo-v1.bin" ] \
    || fail "hash memo not written after cold build"
build "$ASTER" "$WORK/cache" "$WORK/hot.apk" "$WORK/hot.log"
build "$ASTER" "$WORK/cache" "$WORK/serial.apk" \
    "$WORK/serial.log" 1
build "$ASTER" no-cache "$WORK/ref.apk" "$WORK/ref.log"
for f in hot serial ref; do
    [ "$(sha "$WORK/$f.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "$f APK differs from cold APK"
done
pass "cold/hot/serial/--no-cache byte-identical, hash memo written"

# A corrupt memo is ignored (re-hash fallback), never a
# wrong key: the rebuild must stay byte-identical and
# the memo must be rewritten valid.
printf 'garbage-not-a-memo' > "$WORK/cache/hash-memo-v1.bin"
build "$ASTER" "$WORK/cache" "$WORK/corrupt.apk" \
    "$WORK/corrupt.log"
[ "$(sha "$WORK/corrupt.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "corrupt-memo APK differs from cold APK"
build "$ASTER" "$WORK/cache" "$WORK/corrupt2.apk" \
    "$WORK/corrupt2.log"
[ "$(sha "$WORK/corrupt2.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "post-corrupt-memo APK differs from cold APK"
pass "corrupt hash memo ignored, package unchanged"

# Dependency edit leg: a copied dependency archive
# (>64 KiB, so memoised) whose bytes change at the same
# size with a new mtime must miss the archive cache --
# the memo must not serve the stale hash -- while the
# package (same classes) stays byte-identical. An
# mtime-only touch afterwards re-hashes to the same key
# and hits again.
cp "$REPO/依赖库/others/flexbox-2.0.1.aar" "$WORK/dep.aar"
builddep() { # builddep <out.apk> <log>
    env ASTER_T_JOBS=4 ASTER_KEY_DIR="$WORK/keys" \
        "$ASTER" build-t-apk --carrier activity \
        --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" \
        --cache-dir "$WORK/cache-dep" \
        --dependency "$WORK/dep.aar" \
        --package com.example.slim6probe --label slim6probe \
        --so-name slim6probe $STDLIB79 "$WORK/probe.t" \
        -o "$1" > "$2" 2>&1 || { cat "$2"; fail "builddep $1"; }
}
python3 - "$WORK/dep.aar" <<'PYEOF'
import sys, zipfile
path = sys.argv[1]
with zipfile.ZipFile(path, "a") as z:
    z.comment = b"memo-leg-aaaa"
PYEOF
builddep "$WORK/dep1.apk" "$WORK/dep1.log"
builddep "$WORK/dep2.apk" "$WORK/dep2.log"
grep -q "cache archive hit $WORK/dep.aar" "$WORK/dep2.log" \
    || fail "unchanged dependency did not hit archive cache"
python3 - "$WORK/dep.aar" <<'PYEOF'
import sys, zipfile
path = sys.argv[1]
with zipfile.ZipFile(path, "a") as z:
    z.comment = b"memo-leg-bbbb"  # same size, new bytes
PYEOF
builddep "$WORK/dep3.apk" "$WORK/dep3.log"
if grep -q "cache archive hit $WORK/dep.aar" "$WORK/dep3.log"; then
    fail "edited dependency hit archive cache (stale memo hash)"
fi
[ "$(sha "$WORK/dep3.apk")" = "$(sha "$WORK/dep1.apk")" ] \
    || fail "edited-dependency APK differs (same classes)"
touch "$WORK/dep.aar"
builddep "$WORK/dep4.apk" "$WORK/dep4.log"
grep -q "cache archive hit $WORK/dep.aar" "$WORK/dep4.log" \
    || fail "mtime-only touch did not hit archive cache"
[ "$(sha "$WORK/dep4.apk")" = "$(sha "$WORK/dep1.apk")" ] \
    || fail "touched-dependency APK differs"
pass "dependency edit misses, touch hits, package unchanged"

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
    # Old-fail leg: the old binary has no disk hash memo.
    [ ! -f "$WORK/cache-old/hash-memo-v1.bin" ] \
        || fail "old binary wrote a hash memo (leg broken)"
    pass "old binary packages byte-identical, no hash memo (equivalence + old-fail)"
else
    echo "SKIP: ASTER_OLD unset, equivalence leg skipped"
fi
echo "all PASS"
