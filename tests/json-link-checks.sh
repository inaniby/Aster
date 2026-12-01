#!/bin/sh
# JSON-link checks — json-link fix round (方案 (a1)).
#
# Stage 1 (§4.16/§4.17) left `extern fn json_parse` in aster_std.ast
# (KV's kv_json_ok calls it) while the project build only linked each TU's
# own object, so any project that merges the standard library failed at
# link time with `undefined function symbol 'json_parse'`. The fix (a1)
# appends a separately compiled json.o to the link set whenever the link
# set contains the standard library (listed source, merged file import, or
# loaded package file): compiled with the pkgBuildJsonObject recipe
# (byte-identical to `build-cn-obj` and `pack`), cached in build/.cache
# by content hash with a .meta under the same version/flags/src/obj
# discipline as a TU, covered by the APK fingerprint and the daemon's dep
# sweep. A standard library without a neighbouring json.ast (the old
# 1728-line copy) is skipped silently and the old link error stands.
# `aster test` links the same object.
#
# Layout: [1/6] strict build; [2/6] source guards; [3/6] locate a runner;
# [4/6] minimal projects (zh/en import, no import); [5/6] cache reuse +
# staleness + the old stdlib skip; [6/6] `aster test` links json.o too,
# plus the mutation layer.
#
# Run from the repo root, e.g.
#   ASTER_BIN=... sh tests/json-link-checks.sh
# With ASTER_BIN unset it builds the compiler itself (the strict build).
set -u
cd "$(dirname "$0")/.."
W=out/json-link
OUT="$W/bin"
case "$W" in /*) ;; *) W="$PWD/$W";; esac  # zh_run cd's into project
case "$OUT" in /*) ;; *) OUT="$PWD/$OUT";; esac  # dirs, so the paths
mkdir -p "$OUT" "$W"                      # they use must stay absolute

# ---------------------------------------------------------------------------
# [1/6] Strict build. The binary under test must compile warning-free.
# ---------------------------------------------------------------------------
printf '%s\n' '[1/6] Strict build: -Wall -Wextra -Wpedantic -Werror, 0 warnings'
if [ -n "${ASTER_BIN:-}" ]; then
    cp "$ASTER_BIN" "$OUT/aster"
    chmod +x "$OUT/aster"
    printf '%s\n' "  ASTER_BIN=$ASTER_BIN (copied, not rebuilt)"
else
    ${CXX:-c++} -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -I src \
        src/aster.cpp -o "$OUT/aster" 2>"$W/build.err" \
        || { echo "FAIL: strict build:" >&2; cat "$W/build.err" >&2; exit 1; }
    printf '%s\n' '  built from src/aster.cpp'
fi

# ---------------------------------------------------------------------------
# [2/6] Source guards. Each piece of the (a1) wiring must be present, so a
# later refactor that deletes one of them turns this suite red instead of
# silently dropping the link.
# ---------------------------------------------------------------------------
printf '%s\n' '[2/6] Source guards: the (a1) wiring is present'
guard(){ # guard <description> <fixed string>
    if ! grep -qF "$2" src/aster.cpp; then
        echo "FAIL: guard lost — $1" >&2; exit 1
    fi
    printf 'PASS: guard holds — %s\n' "$1"
}
guard 'the stdlib trigger scan exists' \
    'static bool jsonLinkFindStdlib(const std::vector<std::string>& candidates,'
guard 'the trigger matches the standard library by basename' \
    'if (baseNameOf(cand) != "aster_std.ast") continue;'
guard 'a stdlib without a neighbouring json.ast is skipped silently' \
    '// This copy has no json.ast beside it — try the next candidate'
guard 'the append helper exists' \
    'static bool appendJsonObjectIfStdlibLinked(const std::vector<std::string>& candidates,'
guard 'json.o is compiled with the pack recipe' \
    'pkgBuildJsonObject(jsonPath, tmp);'
guard 'the cache name carries the content hash' \
    'const std::string key = sha256Hex(std::string(kVersion) + "|cn-json|" +'
guard 'reuse validates the .meta like a TU' \
    'readProjectCacheMetaForReuse(metaPath, objPath, "json", jsonPath, srcHash, &objHash)'
guard 'the .meta records json.ast as a dep' \
    'projectCacheMetaText("json", jsonPath, srcHash, objHash,'
guard 'the project build calls the helper after the TU loop' \
    '// json-link (a1): when the link set contains the standard library,'
guard 'the test loop calls the same helper' \
    '// json-link (a1): same rule as the project build —'

# ---------------------------------------------------------------------------
# [3/6] Locate the runner. Without qemu-aarch64 (or an AArch64 host) the
# run checks SKIP cleanly; the guards above already ran.
# ---------------------------------------------------------------------------
printf '%s\n' '[3/6] Locate a runner for AArch64 ELFs'
run(){ sh tests/run-aarch64.sh "$@"; }
if ! command -v qemu-aarch64 >/dev/null 2>&1 && [ "$(uname -m)" != "aarch64" ]; then
    echo "SKIP: json-link coverage needs qemu-aarch64 (or an AArch64 host)"
    exit 0
fi
printf '%s\n' 'PASS: tools ready'

# ---------------------------------------------------------------------------
# [4/6] Minimal projects. Importing the standard library must build and
# run for 42 in both languages, and the cache must hold a json.o with a
# .meta that records json.ast as a dep; a project that does not import it
# must build and run for 42 with no json.o anywhere in its cache.
# ---------------------------------------------------------------------------
printf '%s\n' '[4/6] Minimal projects: import builds and runs 42, json.o cached'
mkproj(){ # mkproj <name> <lang: zh|en> <import: yes|no>
    d="$W/$1"; mkdir -p "$d/src"
    ln -sfn "$PWD/stdlib" "$d/stdlib"
    if [ "$2" = zh ]; then
        cat > "$d/aster.proj" <<'EOF'
[language]
default = "zh"
"stdlib/aster_std.ast" = "en"
src/main.ast
EOF
    else
        cat > "$d/aster.proj" <<'EOF'
[language]
default = "en"
src/main.ast
EOF
    fi
}
zh_main(){ # zh_main <dir> <import: yes|no>
    if [ "$2" = yes ]; then
        cat > "$1/src/main.ast" <<'EOF'
// aster:language=zh
导入 "../stdlib/aster_std.ast"
方法 启动方法(): 整数
返回 42
结束 方法
EOF
    else
        cat > "$1/src/main.ast" <<'EOF'
// aster:language=zh
方法 启动方法(): 整数
返回 42
结束 方法
EOF
    fi
}
en_main(){ # en_main <dir> <import: yes|no>
    if [ "$2" = yes ]; then
        cat > "$1/src/main.ast" <<'EOF'
// aster:language=en
include "../stdlib/aster_std.ast";
fn main(): i32 { return 42; }
EOF
    else
        cat > "$1/src/main.ast" <<'EOF'
// aster:language=en
fn main(): i32 { return 42; }
EOF
    fi
}
proj_run(){ # proj_run <name> <expected exit>
    n="$1"; want="$2"
    (cd "$W/$n" && rm -rf build && "$OUT/aster" build --no-daemon >"$W/$n.build.log" 2>&1) \
        || { echo "FAIL: $n — project build failed:" >&2; cat "$W/$n.build.log" >&2; return 1; }
    run "$W/$n/build/$n" >/dev/null 2>&1 && e=0 || e=$?
    [ "$e" -gt 127 ] && e=$((e-256))
    if [ "$e" != "$want" ]; then
        echo "FAIL: $n — exit $e, want $want" >&2; return 1
    fi
    printf 'PASS: %-24s exit %s\n' "$n" "$e"
}
json_cached(){ # json_cached <name> — a json.o and its .meta must be in the cache
    n="$1"
    found=0
    for f in "$W/$n"/build/.cache/cn-json-*.o; do
        [ -e "$f" ] || continue
        found=1
        m="${f%.o}.meta"
        [ -e "$m" ] || { echo "FAIL: $n — json.o without its .meta" >&2; return 1; }
        grep -q '^dep .*json\.ast$' "$m" \
            || { echo "FAIL: $n — .meta does not record json.ast as a dep" >&2; return 1; }
    done
    [ "$found" = 1 ] || { echo "FAIL: $n — no json.o in build/.cache" >&2; return 1; }
    printf 'PASS: %-24s json.o cached with .meta dep\n' "$n"
}
json_absent(){ # json_absent <name> — no json.o may be in the cache
    n="$1"
    for f in "$W/$n"/build/.cache/cn-json-*.o; do
        if [ -e "$f" ]; then
            echo "FAIL: $n — unexpected json.o in build/.cache" >&2; return 1
        fi
    done
    printf 'PASS: %-24s no json.o in cache\n' "$n"
}
failed=0
mkproj jl-zh-import zh yes; zh_main "$W/jl-zh-import" yes
proj_run jl-zh-import 42 || failed=1
json_cached jl-zh-import || failed=1
mkproj jl-en-import en yes; en_main "$W/jl-en-import" yes
proj_run jl-en-import 42 || failed=1
json_cached jl-en-import || failed=1
mkproj jl-noimport zh no; zh_main "$W/jl-noimport" no
proj_run jl-noimport 42 || failed=1
json_absent jl-noimport || failed=1
[ "$failed" = 0 ] || exit 1

# ---------------------------------------------------------------------------
# [5/6] Cache reuse and staleness, and the old-stdlib skip. The project
# uses its own copy of the standard library (so edits never touch the
# repo): a second build must reuse the json.o (mtime untouched, verbose
# says so), and after json.ast gains a function the rebuild must produce
# a new json.o that defines it. A tiny stand-in standard library with no
# json.ast beside it must build and run with no json.o in the cache.
# ---------------------------------------------------------------------------
printf '%s\n' '[5/6] Cache: reuse, staleness, and the old-stdlib skip'
# --- fakestd: a private copy of the standard library.
d="$W/jl-fakestd"; mkdir -p "$d/src" "$d/fakestd"
cp "$PWD/stdlib/aster_std.ast" "$PWD/stdlib/json.ast" "$d/fakestd/"
cat > "$d/aster.proj" <<'EOF'
[language]
default = "zh"
"fakestd/aster_std.ast" = "en"
src/main.ast
EOF
cat > "$d/src/main.ast" <<'EOF'
// aster:language=zh
导入 "../fakestd/aster_std.ast"
方法 启动方法(): 整数
返回 42
结束 方法
EOF
(cd "$d" && rm -rf build && "$OUT/aster" build --no-daemon >"$W/jl-fakestd.build.log" 2>&1) \
    || { echo "FAIL: jl-fakestd — first build failed:" >&2; cat "$W/jl-fakestd.build.log" >&2; exit 1; }
run "$d/build/jl-fakestd" >/dev/null 2>&1 && e=0 || e=$?
[ "$e" = 42 ] || { echo "FAIL: jl-fakestd — exit $e, want 42" >&2; exit 1; }
printf 'PASS: %-24s exit 42\n' 'jl-fakestd'
json_cached jl-fakestd || exit 1
json_o=$(ls "$d"/build/.cache/cn-json-*.o | head -1)
mt1=$(stat -c %Y "$json_o")
(cd "$d" && "$OUT/aster" build --no-daemon --verbose >"$W/jl-fakestd.second.log" 2>&1) \
    || { echo "FAIL: jl-fakestd — second build failed:" >&2; cat "$W/jl-fakestd.second.log" >&2; exit 1; }
grep -q 'reused .*fakestd/json\.ast' "$W/jl-fakestd.second.log" \
    || { echo "FAIL: jl-fakestd — second build did not reuse json.o" >&2; cat "$W/jl-fakestd.second.log" >&2; exit 1; }
mt2=$(stat -c %Y "$json_o")
[ "$mt1" = "$mt2" ] || { echo "FAIL: jl-fakestd — json.o rewritten on a no-change build" >&2; exit 1; }
printf 'PASS: %-24s json.o reused (mtime stable)\n' 'jl-fakestd'
# --- staleness: a new function in json.ast must reach the linked object.
cat >> "$d/fakestd/json.ast" <<'EOF'
fn json_link_probe(): i32 { return 7; }
EOF
(cd "$d" && "$OUT/aster" build --no-daemon >"$W/jl-fakestd.stale.log" 2>&1) \
    || { echo "FAIL: jl-fakestd — rebuild after json.ast edit failed:" >&2; cat "$W/jl-fakestd.stale.log" >&2; exit 1; }
run "$d/build/jl-fakestd" >/dev/null 2>&1 && e=0 || e=$?
[ "$e" = 42 ] || { echo "FAIL: jl-fakestd — exit $e after edit, want 42" >&2; exit 1; }
new_count=$(ls "$d"/build/.cache/cn-json-*.o | wc -l)
[ "$new_count" = 2 ] || { echo "FAIL: jl-fakestd — expected 2 json.o files after edit, got $new_count" >&2; exit 1; }
if command -v readelf >/dev/null 2>&1; then
    found_probe=0
    for o in "$d"/build/.cache/cn-json-*.o; do
        if readelf -s "$o" 2>/dev/null | grep -qw json_link_probe; then found_probe=1; fi
    done
    [ "$found_probe" = 1 ] \
        || { echo "FAIL: jl-fakestd — no json.o defines json_link_probe" >&2; exit 1; }
    printf 'PASS: %-24s edit reached the linked json.o\n' 'jl-fakestd'
else
    printf 'PASS: %-24s cache key moved after edit (readelf absent)\n' 'jl-fakestd'
fi
# --- oldstd: a stand-in standard library with no json.ast beside it.
d="$W/jl-oldstd"; mkdir -p "$d/src" "$d/oldstd"
cat > "$d/oldstd/aster_std.ast" <<'EOF'
fn add1(x: i32): i32 { return x + 1; }
EOF
cat > "$d/aster.proj" <<'EOF'
[language]
default = "en"
src/main.ast
EOF
cat > "$d/src/main.ast" <<'EOF'
// aster:language=en
include "../oldstd/aster_std.ast";
fn main(): i32 { return add1(41); }
EOF
(cd "$d" && rm -rf build && "$OUT/aster" build --no-daemon >"$W/jl-oldstd.build.log" 2>&1) \
    || { echo "FAIL: jl-oldstd — build failed:" >&2; cat "$W/jl-oldstd.build.log" >&2; exit 1; }
run "$d/build/jl-oldstd" >/dev/null 2>&1 && e=0 || e=$?
[ "$e" = 42 ] || { echo "FAIL: jl-oldstd — exit $e, want 42" >&2; exit 1; }
printf 'PASS: %-24s exit 42\n' 'jl-oldstd'
json_absent jl-oldstd || exit 1

# ---------------------------------------------------------------------------
# [6/6] `aster test` links json.o too, and the mutation layer. The test
# file imports the standard library (its TU carries the json_parse UND),
# so without the test-loop call the link fails. m1 removes the whole
# append (the minimal project must fail to link again); m2 removes only
# the test-loop call (the test run must fail).
# ---------------------------------------------------------------------------
printf '%s\n' '[6/6] aster test links json.o; mutations must turn the suite red'
d="$W/jl-testproj"; mkdir -p "$d/src" "$d/tests"
ln -sfn "$PWD/stdlib" "$d/stdlib"
cat > "$d/aster.proj" <<'EOF'
name json_link_tests
[language]
default = "en"
src/lib.ast
test tests/basic.ast
EOF
cat > "$d/src/lib.ast" <<'EOF'
// aster:language=en
fn helper(): i32 { return 1; }
EOF
cat > "$d/tests/basic.ast" <<'EOF'
// aster:language=en
include "../stdlib/aster_std.ast";
fn main(): i32 { return helper() - 1; }
EOF
(cd "$d" && rm -rf build && "$OUT/aster" test >"$W/jl-testproj.log" 2>&1) \
    || { echo "FAIL: jl-testproj — aster test failed:" >&2; cat "$W/jl-testproj.log" >&2; exit 1; }
grep -q 'PASS tests/basic.ast' "$W/jl-testproj.log" \
    || { echo "FAIL: jl-testproj — test did not PASS:" >&2; cat "$W/jl-testproj.log" >&2; exit 1; }
grep -q '0 failed' "$W/jl-testproj.log" \
    || { echo "FAIL: jl-testproj — expected 0 failed:" >&2; cat "$W/jl-testproj.log" >&2; exit 1; }
printf 'PASS: %-24s aster test PASS, 0 failed\n' 'jl-testproj'
build_mutant(){ # build_mutant <tag> <sed-expr>
    m="$1"
    sed "$2" src/aster.cpp > "$OUT/$m.cpp"
    if ! ${CXX:-c++} -std=c++17 -O0 -w -I src "$OUT/$m.cpp" -o "$OUT/$m.aster" 2>"$OUT/$m.err"; then
        echo "FAIL: mutant $m does not build" >&2; sed -n '1,3p' "$OUT/$m.err" >&2; exit 1
    fi
}
# m1: the helper never appends — the minimal zh project must fail at link
# time with the original error.
build_mutant m1 's/if (!jsonLinkFindStdlib(candidates, jsonPath)) return false;/if (true) return false;/'
if (cd "$W/jl-zh-import" && rm -rf build && "$OUT/m1.aster" build --no-daemon >"$W/m1.log" 2>&1); then
    echo "FAIL: under mutation m1, jl-zh-import still builds — the append did not go away" >&2; exit 1
fi
grep -q "undefined function symbol 'json_parse'" "$W/m1.log" \
    || { echo "FAIL: under mutation m1, the link did not fail on json_parse:" >&2; cat "$W/m1.log" >&2; exit 1; }
printf '  %-42s %s\n' "m1" "jl-zh-import fails on json_parse again (the append is gone)"
# m2: only the test-loop call is gone — the test run must fail.
build_mutant m2 's|appendJsonObjectIfStdlibLinked(testLinkCandidates, "build/.cache",|if (false) appendJsonObjectIfStdlibLinked(testLinkCandidates, "build/.cache",|'
if (cd "$W/jl-testproj" && rm -rf build && "$OUT/m2.aster" test >"$W/m2.log" 2>&1); then
    echo "FAIL: under mutation m2, jl-testproj still passes — the test-loop call did not go away" >&2; exit 1
fi
printf '  %-42s %s\n' "m2" "jl-testproj fails (the test-loop call is gone)"

printf '%s\n' 'ALL JSON-LINK CHECKS PASSED'
