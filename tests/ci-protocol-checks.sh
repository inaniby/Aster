#!/bin/sh
# tests/ci-protocol-checks.sh -- self-tests for the CI trust layer.
#
# tests/ci.sh is only as trustworthy as the two mechanisms it relies on:
# tests/lib/verdict.sh (the 0/77/1 exit protocol) and tests/lib/cxx-cache.sh
# (build once per run).  A regression in either would let a red run look green,
# so both are exercised here with child shells and a fake compiler.

set -u
. tests/lib/tmpdir.sh

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd) || exit 1
. "$HERE/lib/verdict.sh"

aster_require_cmd sha256sum "sha256sum is required to test the build cache"
aster_require_cmd cmp "cmp is required to compare cached outputs"

TMP=$(mktemp -d "${TMPDIR:-/tmp}/aster-ci-protocol.XXXXXX") || aster_fail "cannot create a temporary directory"
cleanup() { rm -rf "$TMP"; }
trap cleanup EXIT HUP INT TERM

PASSED=0
FAILED=0

pass() { PASSED=$((PASSED + 1)); printf 'PASS: %s\n' "$1"; }
fail() { FAILED=$((FAILED + 1)); printf 'FAIL: %s\n' "$1" >&2; }

# check_verdict NAME EXPECTED_RC EXPECTED_TEXT CODE
# Runs CODE in a fresh shell with verdict.sh sourced.
check_verdict() {
    name=$1
    want_rc=$2
    want_text=$3
    code=$4
    out=$(sh -c '. "$1"; eval "$2"' sh "$HERE/lib/verdict.sh" "$code" 2>&1)
    rc=$?
    ok=1
    [ "$rc" -eq "$want_rc" ] || ok=0
    if [ -n "$want_text" ]; then
        case "$out" in
            *"$want_text"*) : ;;
            *) ok=0 ;;
        esac
    fi
    if [ "$ok" -eq 1 ]; then
        pass "$name"
    else
        fail "$name (rc=$rc, wanted $want_rc; output: $out)"
    fi
}

# ---------------------------------------------------------------------------
# verdict.sh
# ---------------------------------------------------------------------------
if [ "$ASTER_EXIT_PASS" -eq 0 ] && [ "$ASTER_EXIT_SKIP" -eq 77 ] \
        && [ "$ASTER_EXIT_FAIL" -eq 1 ]; then
    pass "verdict constants are 0/77/1"
else
    fail "verdict constants are $ASTER_EXIT_PASS/$ASTER_EXIT_SKIP/$ASTER_EXIT_FAIL, wanted 0/77/1"
fi

check_verdict "aster_skip exits 77 and prints its reason" 77 \
    "SKIP: qemu is absent" 'aster_skip "qemu is absent"'

check_verdict "aster_skip without a reason exits 1" 1 \
    "aster_skip needs a reason" 'aster_skip'

check_verdict "aster_fail exits 1 with its reason" 1 \
    "FAIL: assertion did not hold" 'aster_fail "assertion did not hold"'

check_verdict "aster_require_cmd passes for an installed tool" 0 "" \
    'aster_require_cmd sh "sh is missing"'

check_verdict "aster_require_cmd skips 77 for a missing tool" 77 \
    "SKIP: required tool absent" \
    'aster_require_cmd aster-tool-that-does-not-exist-9f3a "required tool absent"'

: > "$TMP/existing-file"
check_verdict "aster_require_file passes for an existing file" 0 "" \
    "aster_require_file '$TMP/existing-file' 'missing file'"

check_verdict "aster_require_file skips 77 for a missing file" 77 \
    "SKIP: required file absent" \
    'aster_require_file /nonexistent/aster-ci-protocol "required file absent"'

# ---------------------------------------------------------------------------
# cxx-cache.sh
# ---------------------------------------------------------------------------
WORK="$TMP/work"
mkdir -p "$WORK/src" || aster_fail "cannot create $WORK"

cat > "$WORK/fake-cxx" <<'FAKE'
#!/bin/sh
printf 'real-cxx' >> "$REAL_CXX_LOG"
for a in "$@"; do printf '|%s' "$a" >> "$REAL_CXX_LOG"; done
printf '\n' >> "$REAL_CXX_LOG"
out=""
while [ "$#" -gt 0 ]; do
    case "$1" in
        -o) out=$2; shift 2 ;;
        *) shift ;;
    esac
done
if [ -n "$out" ]; then printf 'fake-output\n' > "$out"; fi
exit 0
FAKE
chmod +x "$WORK/fake-cxx"

printf 'int main(void){return 0;}\n' > "$WORK/src/aster.cpp"
HASH=$(sha256sum "$WORK/src/aster.cpp" | awk '{print $1}') \
    || aster_fail "sha256sum failed"
printf 'cached-binary\n' > "$WORK/aster-bin"
chmod +x "$WORK/aster-bin"
: > "$WORK/real.log"

# cache ARGS...  Runs the wrapper from $WORK with the cache environment set.
cache() {
    ( cd "$WORK" && REAL_CXX="$WORK/fake-cxx" REAL_CXX_LOG="$WORK/real.log" \
        ASTER_BIN="$WORK/aster-bin" ASTER_SOURCE_HASH="$HASH" \
        sh "$HERE/lib/cxx-cache.sh" "$@" )
}

# expect_forward NAME ARGS...  A cache miss must reach the real compiler.
expect_forward() {
    name=$1
    shift
    : > "$WORK/real.log"
    if cache "$@"; then
        if [ -s "$WORK/real.log" ]; then
            pass "$name"
        else
            fail "$name (real compiler was not invoked)"
        fi
    else
        fail "$name (wrapper exited nonzero)"
    fi
}

rm -f "$WORK/out-hit"
: > "$WORK/real.log"
if cache -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror \
        src/aster.cpp -o out-hit; then
    if [ -s "$WORK/real.log" ]; then
        fail "cache hit builds src/aster.cpp without the compiler"
    elif cmp -s "$WORK/aster-bin" "$WORK/out-hit"; then
        pass "cache hit copies the strict binary and skips the compiler"
    else
        fail "cache hit produced output different from ASTER_BIN"
    fi
else
    fail "cache hit exited nonzero"
fi

: > "$WORK/real.log"
if cache -std=c++17 -O2 -Wall -Wextra -pedantic -Werror \
        src/aster.cpp -o /dev/null; then
    if [ -s "$WORK/real.log" ]; then
        fail "cache hit for /dev/null invoked the compiler"
    else
        pass "cache hit for /dev/null writes nothing"
    fi
else
    fail "cache hit for /dev/null exited nonzero"
fi

: > "$WORK/real.log"
if cache -std=c++17 -O2 src/aster.cpp -o "$WORK/aster-bin"; then
    if [ -s "$WORK/real.log" ]; then
        fail "cache hit targeting ASTER_BIN invoked the compiler"
    else
        pass "cache hit targeting ASTER_BIN is a no-op"
    fi
else
    fail "cache hit targeting ASTER_BIN exited nonzero"
fi

expect_forward "cache miss for a different optimization level" \
    -std=c++17 -O0 -Wall src/aster.cpp -o out-o0
expect_forward "cache miss for a static link" \
    -std=c++17 -O2 -static src/aster.cpp -o out-static
expect_forward "cache miss with debug info" \
    -std=c++17 -O2 -g src/aster.cpp -o out-g
expect_forward "cache miss with -c" \
    -std=c++17 -O2 -c src/aster.cpp -o out-c.o
expect_forward "cache miss with a preprocessor define" \
    -std=c++17 -O2 -DEXTRA=1 src/aster.cpp -o out-define
expect_forward "cache miss with a sanitizer" \
    -std=c++17 -O2 -fsanitize=address src/aster.cpp -o out-asan
expect_forward "cache miss for a different source" \
    -std=c++17 -O2 other.cpp -o out-other
expect_forward "cache miss for two translation units" \
    -std=c++17 -O2 src/aster.cpp other.cpp -o out-two
expect_forward "cache miss without -o" \
    -std=c++17 -O2 -fsyntax-only src/aster.cpp

printf 'int main(void){return 1;}\n' > "$WORK/src/aster.cpp"
expect_forward "cache miss when src/aster.cpp no longer matches the hash" \
    -std=c++17 -O2 src/aster.cpp -o out-mutated
printf 'int main(void){return 0;}\n' > "$WORK/src/aster.cpp"

: > "$WORK/real.log"
if ( cd "$WORK" && REAL_CXX="$WORK/fake-cxx" REAL_CXX_LOG="$WORK/real.log" \
        sh "$HERE/lib/cxx-cache.sh" -std=c++17 -O2 src/aster.cpp -o out-noenv ); then
    if [ -s "$WORK/real.log" ]; then
        pass "cache is disabled without ASTER_BIN or ASTER_SOURCE_HASH"
    else
        fail "cache was used without ASTER_BIN or ASTER_SOURCE_HASH"
    fi
else
    fail "cache-disabled run exited nonzero"
fi

# ---------------------------------------------------------------------------
# baseline.sh
# ---------------------------------------------------------------------------
BASE_TMP="$TMP/baseline"
mkdir -p "$BASE_TMP/src/common" "$BASE_TMP/tests/baseline/v9.9-dev" "$BASE_TMP/examples"
printf '%s\n' '#define ASTER_VERSION_STRING "9.9-dev"' > "$BASE_TMP/src/common/common.h"
: > "$BASE_TMP/examples/foo.ast"
GOOD_SHA=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef

write_base() {
    printf '%s\n' "$@" > "$BASE_TMP/tests/baseline/v9.9-dev/example-hashes.txt"
}
write_base "foo.build-so $GOOD_SHA" "foo.build-elf FAILED"

check_baseline() {
    name=$1
    want_rc=$2
    want_text=$3
    out=$(cd "$BASE_TMP" && ASTER_BASELINE_ROOT=tests/baseline \
        sh -c '. "$1"; aster_baseline_file' sh "$HERE/lib/baseline.sh" 2>&1)
    rc=$?
    ok=1
    [ "$rc" -eq "$want_rc" ] || ok=0
    case "$out" in
        *"$want_text"*) : ;;
        *) ok=0 ;;
    esac
    if [ "$ok" -eq 1 ]; then
        pass "$name"
    else
        fail "$name (rc=$rc, wanted $want_rc; output: $out)"
    fi
}

check_baseline "baseline resolves the snapshot named by ASTER_VERSION_STRING" 0 \
    "tests/baseline/v9.9-dev/example-hashes.txt"

write_base "foo.build-so $GOOD_SHA" "foo.build-so $GOOD_SHA"
check_baseline "baseline rejects duplicate keys" 1 "duplicate keys"

write_base "foo.build-so deadbeef"
check_baseline "baseline rejects a malformed digest" 1 \
    "neither FAILED nor a 64-hex digest"

write_base "stale.build-so $GOOD_SHA"
check_baseline "baseline rejects a row whose example is gone" 1 \
    "missing example examples/stale.ast"

write_base "foo.build-so $GOOD_SHA"
mv "$BASE_TMP/tests/baseline/v9.9-dev" "$BASE_TMP/tests/baseline/v9.9-dev.off"
check_baseline "baseline fails when the version has no snapshot" 1 \
    "no frozen baseline for v9.9-dev"
mv "$BASE_TMP/tests/baseline/v9.9-dev.off" "$BASE_TMP/tests/baseline/v9.9-dev"

printf '%s\n' '/* no version here */' > "$BASE_TMP/src/common/common.h"
check_baseline "baseline fails when ASTER_VERSION_STRING is missing" 1 \
    "cannot read ASTER_VERSION_STRING"
printf '%s\n' '#define ASTER_VERSION_STRING "9.9-dev"' > "$BASE_TMP/src/common/common.h"

hardcoded=""
for f in "$HERE"/*.sh; do
    [ "$f" = "$HERE/ci-protocol-checks.sh" ] && continue
    if grep -q 'tests/baseline/v[0-9][^/]*/example-hashes.txt' "$f" 2>/dev/null; then
        hardcoded="$hardcoded $f"
    fi
done
if [ -z "$hardcoded" ]; then
    pass "no suite hardcodes a versioned baseline path"
else
    fail "suites hardcode a versioned baseline path:$hardcoded"
fi

# ---------------------------------------------------------------------------
# CI_JOBS validation. A mistyped job count must be a protocol failure (exit 2)
# before any suite runs, not a silent fallback to serial that hides the typo.
# A bounded CI_SUITES keeps a regression here from turning the check into a
# full gate run; the missing-suite verdict is still a failure, never a pass.
# ---------------------------------------------------------------------------
check_ci_jobs() {
    name=$1
    value=$2
    want_text=$3
    # v0.23.80-dev (G-02): the APK-gate skip here is deliberate — this probe
    # is about the CI_JOBS protocol, not the gates — so the allow flag
    # travels with it, or the hardened verdict would fail the probe run.
    out=$(CI_JOBS="$value" CI_OUT="$TMP/ci-jobs-$value" \
        CI_SUITES=ci-jobs-probe-missing.sh CI_SKIP_APK_GATE=1 CI_ALLOW_APK_GATE_SKIP=1 \
        sh "$HERE/ci.sh" 2>&1)
    rc=$?
    ok=1
    [ "$rc" -eq 2 ] || ok=0
    case "$out" in
        *"$want_text"*) : ;;
        *) ok=0 ;;
    esac
    if [ "$ok" -eq 1 ]; then
        pass "$name"
    else
        fail "$name (rc=$rc, wanted 2; output: $out)"
    fi
}

check_ci_jobs "CI_JOBS=0 is rejected before any suite runs" 0 \
    "CI_JOBS must be at least 1"
check_ci_jobs "CI_JOBS=abc is rejected before any suite runs" abc \
    "CI_JOBS must be a positive integer"

# ---------------------------------------------------------------------------
# Gate verdict (G-01/G-02, v0.23.80-dev). The verdict is about evidence, not
# just failures: a suite that exits 0 without a PASS/OK line, and a skipped
# APK gate nobody explicitly allowed, are both red. These probes run the
# real ci.sh against a throwaway suite directory, the same shape the audit
# used for its controlled experiment.
# ---------------------------------------------------------------------------
check_gate() {
    name=$1
    want_rc=$2
    want_text=$3
    shift 3
    # CI_OUT stays private: a green nested run deletes its own output
    # directory, and it must never be the outer gate's ci-artifacts.
    out=$(CI_SUITE_DIR="$GATE_SUITES" CI_OUT="$TMP/gate-out" "$@" sh "$HERE/ci.sh" 2>&1)
    rc=$?
    ok=1
    [ "$rc" -eq "$want_rc" ] || ok=0
    case "$out" in
        *"$want_text"*) : ;;
        *) ok=0 ;;
    esac
    if [ "$ok" -eq 1 ]; then
        pass "$name"
    else
        fail "$name (rc=$rc, wanted $want_rc; output: $out)"
    fi
}

GATE_SUITES="$TMP/gate-suites"
mkdir -p "$GATE_SUITES"
printf '#!/bin/sh\nexit 0\n' > "$GATE_SUITES/zero-assert.sh"
printf '#!/bin/sh\necho "PASS: fake suite asserted"\nexit 0\n' > "$GATE_SUITES/ok.sh"
# Each probe skips the APK gates (no signing work in a protocol probe) and
# allows missing tools, so the verdict under test is only the gate logic.
check_gate "zero-assertion suite fails the gate (G-01)" 1 "without printing an assertion" \
    env CI_SUITES="zero-assert.sh" CI_SKIP_APK_GATE=1 CI_ALLOW_APK_GATE_SKIP=1 CI_ALLOW_MISSING=1
check_gate "skipped APK gates fail without the allow flag (G-02)" 1 "without CI_ALLOW_APK_GATE_SKIP=1" \
    env CI_SUITES="ok.sh" CI_SKIP_APK_GATE=1 CI_ALLOW_MISSING=1
check_gate "asserting suite with an allowed gate skip stays green" 0 "CI SUMMARY: 1 passed" \
    env CI_SUITES="ok.sh" CI_SKIP_APK_GATE=1 CI_ALLOW_APK_GATE_SKIP=1 CI_ALLOW_MISSING=1

# ---------------------------------------------------------------------------
# Coverage ratchet. The gate is only as wide as its suite list, and the
# corpus is only as wide as the examples and the frozen baseline. These are
# floors, not exact counts: they move up with the project, and moving one
# down is a reviewed source change. An unregistered suite is an orphan — it
# exists and nobody runs it.
#
# v0.23.64-dev: "unregistered" used to mean "matches tests/*-checks.sh and is
# not in DEFAULT_SUITES". That is a naming convention, not a property, and it
# is what let four suites sit unrun for dozens of versions — c-ptr-memory-
# structural.sh, e2e-so-scope.sh, regression-symtab.sh and smoke.sh all fail
# the glob. The gate now enumerates *every* tests/*.sh and subtracts an
# explicit allowlist, so a new script is either registered or declared here
# with a reason.
# ---------------------------------------------------------------------------
ROOT=$(CDPATH= cd -- "$HERE/.." && pwd) || aster_fail "cannot resolve the repository root"
registered=$(awk '/^DEFAULT_SUITES="/{f=1;next} f&&/^"$/{f=0} f' "$HERE/ci.sh" \
    | tr ' ' '\n' | grep -E '\.sh$' | LC_ALL=C sort -u)
suite_count=$(printf '%s\n' "$registered" | grep -c .)
examples=$(ls "$ROOT"/examples/*.ast 2>/dev/null | wc -l)
mutations=$(grep -l 'mutant' "$ROOT"/tests/*.sh 2>/dev/null | wc -l)
BASE=$(cd "$ROOT" && ASTER_BASELINE_ROOT=tests/baseline \
    sh -c '. "$1"; aster_baseline_file' sh "$ROOT/tests/lib/baseline.sh" 2>/dev/null)
rows=0
if [ -n "$BASE" ] && [ -f "$ROOT/$BASE" ]; then rows=$(wc -l < "$ROOT/$BASE"); fi
orphans=""
for f in "$ROOT"/tests/*.sh; do
    b=$(basename "$f")
    printf '%s\n' "$registered" | grep -qxF "$b" && continue
    # The allowlist: a script that is not a suite in its own right. Every entry
    # says why, and adding one is a reviewed change.
    case $b in
        # Sourced by the e2e suites; run as a library, never as a suite.
        host-toolchain-probe.sh)      continue ;;
        guest-libc-alias.sh)          continue ;;
        # The runner itself, and the qemu/native prefix the suites put in
        # front of a compiled binary. Neither is a suite.
        ci.sh)                        continue ;;
        run-aarch64.sh)               continue ;;
        # Runs only on the target device (or through a full qemu sysroot);
        # it needs a real dynamic linker and dlopen, which CI does not have.
        run-on-device.sh)             continue ;;
        # A developer driver: it compiles the compiler, checks 20 examples'
        # ELF headers, then invokes a long list of registered suites. It is not
        # in DEFAULT_SUITES because every suite it calls already is — running
        # it in CI would run all of them twice. The check below keeps that
        # claim true.
        smoke.sh)                     continue ;;
        # Release tool, not a suite: it rewrites the tree (selftest is
        # run by hand at bump time, docs/CONTRIBUTING.md).
        bump-version.sh)              continue ;;
    esac
    orphans="$orphans $b"
done
# A driver is only allowed to skip registration while everything it invokes is
# itself registered. Otherwise "it is just a driver" would be a way to add a
# suite that nobody runs.
driver_missing=""
for f in "$ROOT"/tests/smoke.sh; do
    for c in $(grep -oE '(^|/)(tests/)?[a-z0-9][a-z0-9._-]*\.sh' "$f" \
               | sed 's|.*/||' | LC_ALL=C sort -u); do
        [ "$c" = smoke.sh ] && continue
        printf '%s\n' "$registered" | grep -qxF "$c" || driver_missing="$driver_missing $c"
    done
done
absent=""
for b in $registered; do
    [ -f "$ROOT/tests/$b" ] || absent="$absent $b"
done
if [ -n "$driver_missing" ]; then
    fail "tests/smoke.sh invokes suites that are not in DEFAULT_SUITES:$driver_missing"
else
    pass "driver suites: every suite tests/smoke.sh invokes is registered"
fi
if [ "$suite_count" -ge 121 ] && [ "$examples" -ge 120 ] && [ "$rows" -ge 360 ] \
        && [ "$mutations" -ge 30 ] && [ -z "$orphans" ] && [ -z "$absent" ]; then
    pass "coverage ratchet: $suite_count suites, $examples examples, $rows baseline rows, $mutations mutation suites, no orphans"
else
    fail "coverage ratchet: suites=$suite_count (floor 121), examples=$examples (floor 120), baseline_rows=$rows (floor 360), mutation_suites=$mutations (floor 30), unregistered:$orphans, missing:$absent"
fi

# ---------------------------------------------------------------------------
# Verdict
# ---------------------------------------------------------------------------
printf '\nci-protocol: %s checks passed, %s failed\n' "$PASSED" "$FAILED"
if [ "$FAILED" -ne 0 ]; then
    aster_fail "$FAILED protocol check(s) failed"
fi
exit "$ASTER_EXIT_PASS"
