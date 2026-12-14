#!/bin/sh
# tests/registry-memory-checks.sh
#
# Q8 resident-memory budget (incremental-design DESIGN.md §2.5):
# degrade at 256 MB / refuse at 512 MB, source-text degrade at 10 MB.
#
#   [M1] default behaviour unchanged: a daemon build == a cold build
#        (same APK sha), and `serve status` in its normal state prints
#        byte-identically to the cold binary's status (pid/uptime/idle
#        normalised — they vary run to run)
#   [M2] degrade triggers (env thresholds pressed low): status shows
#        `memory: degraded`, the daemon log has the degrade line, and
#        the no-change fast path still hits afterwards
#        (client prints "(0 compiled, N reused)", daemon logs
#        "build: fast-path hit")
#   [M3] refuse triggers (env thresholds pressed lower): the next
#        build request is refused by the daemon, the client cold-runs
#        to a correct APK (same sha as the cold twin), status shows
#        `memory: refused`, the daemon log has the refuse line, and
#        `aster complete` through the refused daemon still works
#   [M4] --no-registry-sharing still works under the degrade latch:
#        a changed build through the degraded daemon == a cold
#        --no-registry-sharing build (same APK sha)
#   [M5] config drift resets the latch: after editing aster.proj the
#        next build re-trips degrade (a second degrade line appears
#        in the daemon log)
#
# Thresholds are pressed with test-only env vars read once at daemon
# startup: ASTER_TEST_DAEMON_MEM_DEGRADE_MB,
# ASTER_TEST_DAEMON_MEM_REFUSE_MB, ASTER_TEST_DAEMON_MEM_SOURCE_MB.
# Defaults (256/512/10) are untouched; an invalid value falls back to
# its own default, and refuse <= degrade falls both back to 256/512.
#
# The daemon is started detached (setsid + --detached) with stdio to a
# log file: a foreground `aster serve` whose parent shell exits
# self-exits via the parent-death check, so the suite must not start
# it in the foreground. A trap stops every service on exit, so a
# failed run leaves no daemon behind.
#
# Override points (env vars):
#   ASTER_BIN       binary under test (default $TMPD/aster-rm; rebuilt
#                   strictly from src/aster.cpp unless RM_NO_REBUILD=1)
#   ASTER_BIN_COLD  cold-control binary (default: same as ASTER_BIN, in
#                   which case the control adds --no-registry-sharing)
#   RM_NO_REBUILD=1 skip the strict rebuild, use $ASTER_BIN as-is
#   ASTER_KEY_DIR   fixed to $HOME/workspace/projects/Aster (keys live in
#                   its .aster/ directory); same key for every twin build
set -eu
. tests/lib/tmpdir.sh

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

export ASTER_KEY_DIR="$HOME/workspace/projects/Aster"
ASTER_BIN="${ASTER_BIN:-$TMPD/aster-rm}"
COLD_BIN="${ASTER_BIN_COLD:-$ASTER_BIN}"
if [ "$COLD_BIN" = "$ASTER_BIN" ]; then COLD_FLAGS="--no-registry-sharing"; else COLD_FLAGS=""; fi
W="$TMPD/rm-checks"
chmod -R u+w "$W" 2>/dev/null || true; rm -rf "$W"; mkdir -p "$W"
PASS_N=0

fail() { echo "FAIL: $*" >&2; exit 1; }
ok() { PASS_N=$((PASS_N + 1)); printf '  %-44s %s\n' "$1" 'ok'; }
sha_file() { sha256sum "$1" | cut -d' ' -f1; }
# run_logged <rcfile> <outfile> <errfile> <workdir> <cmd...>: run <cmd> in
# <workdir>, capturing rc/out/err without tripping set -e.
run_logged() {
    rl_rcfile=$1; rl_outfile=$2; rl_errfile=$3; rl_dir=$4; shift 4
    rl_rc=0
    (cd "$rl_dir" && "$@" > "$rl_outfile" 2> "$rl_errfile") || rl_rc=$?
    echo "$rl_rc" > "$rl_rcfile"
}
# status_norm <file>: pid/uptime/idle vary run to run; the rest must match.
status_norm() { sed -E 's/pid [0-9]+/pid N/; s/uptime: [0-9]+ s/uptime: N s/; s/idle: [0-9]+ s/idle: N s/' "$1"; }

write_fixture() { # <dir>
    rm -rf "$1"; mkdir -p "$1/src"
    cat > "$1/aster.proj" <<'PROJ'
kind apk
package com.example.rmem
name rmem
label 计数器
src/main.ast
src/counter.ast
src/extra1.ast
src/extra2.ast
PROJ
    cat > "$1/src/counter.ast" <<'SRC'
变量 计数: 整数 = 41
方法 增加(步长: 整数): 整数
    计数 = 计数 + 步长
    返回 计数
结束 方法
SRC
    cat > "$1/src/extra1.ast" <<'SRC'
变量 备用一: 整数 = 1
方法 取一(): 整数
    返回 备用一
结束 方法
SRC
    cat > "$1/src/extra2.ast" <<'SRC'
变量 备用二: 整数 = 2
方法 取二(): 整数
    返回 备用二
结束 方法
SRC
    cat > "$1/src/main.ast" <<'SRC'
方法 ANativeActivity_onCreate(活动: 指针, 保存状态: 指针, 保存大小: 整数): 整数
    返回 增加(1) + 取一() + 取二()
结束 方法
SRC
}

# start_daemon <bin> <proj> <sockdir> <logfile> [VAR=val ...]:
# start detached with the given env (threshold overrides); the status
# query uses the same binary as the daemon (the daemon checks the
# caller's binary identity).
start_daemon() {
    sd_bin=$1; sd_proj=$2; sd_sock=$3; sd_log=$4; shift 4
    # shellcheck disable=SC2086
    setsid env "$@" "$sd_bin" serve --project "$sd_proj" --socket-dir "$sd_sock" --detached \
        > "$sd_log" 2>&1 < /dev/null &
    sleep 2
    "$sd_bin" serve status --project "$sd_proj" > "$W/status-tmp.log" 2>&1 ||
        { echo "FAIL: daemon did not come up for $sd_proj:" >&2; cat "$sd_log" >&2; exit 1; }
}
stop_daemon() { # <bin> <proj>
    "$1" serve stop --project "$2" > /dev/null 2>&1 || true
}
stop_all() {
    stop_daemon "$ASTER_BIN" "$PROJ"
    stop_daemon "$COLD_BIN" "$TWIN"
}
trap stop_all EXIT

PROJ="$W/proj"
TWIN="$W/twin"
SOCK_PROJ="$PROJ/build/.cache"
SOCK_TWIN="$TWIN/build/.cache"

echo "[0/5] source guards: Q8 memory-budget code"
for needle in \
    'daemonResidentKb' \
    'daemonMemoryDegrade' \
    'daemonMemoryRefuse' \
    'daemonMemoryCheckRss' \
    'daemonMemoryCheckSource' \
    'ASTER_TEST_DAEMON_MEM_DEGRADE_MB' \
    'ASTER_TEST_DAEMON_MEM_REFUSE_MB' \
    'ASTER_TEST_DAEMON_MEM_SOURCE_MB' \
    'memoryState' \
    'resident memory limit exceeded' \
    'memory degrade:' \
    'memory refuse:'; do
    grep -qF -- "$needle" src/aster.cpp || fail "source guard missing: $needle"
done
ok "Q8 memory-budget code present"

if [ "${RM_NO_REBUILD:-0}" = 1 ]; then
    echo "[1/5] using ASTER_BIN as-is (RM_NO_REBUILD=1)"
else
    echo "[1/5] compiling aster (strict: -Wall -Wextra -Werror)"
    ${CXX:-c++} -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -o "$ASTER_BIN" src/aster.cpp
fi

echo "[1/5] fixtures: small bilingual APK project + twin"
write_fixture "$PROJ"
write_fixture "$TWIN"

echo "[M1] default behaviour unchanged"
start_daemon "$ASTER_BIN" "$PROJ" "$SOCK_PROJ" "$W/daemon-m1.log"
# Daemon build through the new binary.
run_logged "$W/m1-daemon.rc" "$W/m1-daemon.out" "$W/m1-daemon.err" "$PROJ" \
    env ASTER_KEY_DIR="$ASTER_KEY_DIR" ASTER_DAEMON=1 "$ASTER_BIN" build --jobs 1
[ "$(cat "$W/m1-daemon.rc")" = 0 ] || fail "M1 daemon build failed (see $W/m1-daemon.err)"
sha_file "$PROJ/build/rmem.apk" > "$W/m1-daemon.prod"
"$ASTER_BIN" serve status --project "$PROJ" > "$W/m1-status.log" 2>&1
grep -q 'requests: 1, cached files: 4' "$W/m1-status.log" ||
    fail "M1 status did not report the build (see $W/m1-status.log)"
grep -q 'memory:' "$W/m1-status.log" &&
    fail "M1 status must not show a memory line in the normal state"
# Cold twin build.
# shellcheck disable=SC2086
run_logged "$W/m1-cold.rc" "$W/m1-cold.out" "$W/m1-cold.err" "$TWIN" \
    env ASTER_KEY_DIR="$ASTER_KEY_DIR" "$COLD_BIN" build --jobs 1 $COLD_FLAGS --no-daemon
[ "$(cat "$W/m1-cold.rc")" = 0 ] || fail "M1 cold build failed (see $W/m1-cold.err)"
sha_file "$TWIN/build/rmem.apk" > "$W/m1-cold.prod"
cmp -s "$W/m1-daemon.prod" "$W/m1-cold.prod" ||
    fail "M1 daemon build product differs from cold"
if [ "$COLD_BIN" != "$ASTER_BIN" ]; then
    # True cross-binary check: the cold daemon serves one build too,
    # so both statuses describe one build each; they must then match
    # except for pid/uptime/idle and the project path.
    start_daemon "$COLD_BIN" "$TWIN" "$SOCK_TWIN" "$W/daemon-m1-cold.log"
    run_logged "$W/m1-cdaemon.rc" "$W/m1-cdaemon.out" "$W/m1-cdaemon.err" "$TWIN" \
        env ASTER_KEY_DIR="$ASTER_KEY_DIR" ASTER_DAEMON=1 "$COLD_BIN" build --jobs 1
    [ "$(cat "$W/m1-cdaemon.rc")" = 0 ] || fail "M1 cold-daemon build failed (see $W/m1-cdaemon.err)"
    sha_file "$TWIN/build/rmem.apk" > "$W/m1-cdaemon.prod"
    cmp -s "$W/m1-daemon.prod" "$W/m1-cdaemon.prod" ||
        fail "M1 cold-daemon product differs from the new daemon"
    "$COLD_BIN" serve status --project "$TWIN" > "$W/m1-status-cold.log" 2>&1
    status_norm "$W/m1-status.log" > "$W/m1-status.n"
    status_norm "$W/m1-status-cold.log" > "$W/m1-status-cold.n"
    # The last-build counts are per-daemon history (the new daemon
    # compiled fresh, the cold daemon fast-pathed a twin the cold
    # build had just produced), not output format: normalise them.
    sed -E -i 's#, project .*#, project P#; s#socket: .*#socket: S#; s#, last build: [0-9]+ compiled, [0-9]+ reused#, last build: X#; s#, no build yet#, last build: X#' "$W/m1-status.n"
    sed -E -i 's#, project .*#, project P#; s#socket: .*#socket: S#; s#, last build: [0-9]+ compiled, [0-9]+ reused#, last build: X#; s#, no build yet#, last build: X#' "$W/m1-status-cold.n"
    cmp -s "$W/m1-status.n" "$W/m1-status-cold.n" ||
        fail "M1 normal-state status differs from the cold binary (see $W/m1-status*.n)"
    stop_daemon "$COLD_BIN" "$TWIN"
    ok "M1 default: daemon == cold, status byte-identical"
else
    ok "M1 default: daemon == cold (cross-binary status check skipped: same binary)"
fi
stop_daemon "$ASTER_BIN" "$PROJ"

echo "[M2] degrade triggers (thresholds pressed: degrade 1 MB, refuse 10 GB)"
start_daemon "$ASTER_BIN" "$PROJ" "$SOCK_PROJ" "$W/daemon-m2.log" \
    ASTER_TEST_DAEMON_MEM_DEGRADE_MB=1 ASTER_TEST_DAEMON_MEM_REFUSE_MB=10000
run_logged "$W/m2-b1.rc" "$W/m2-b1.out" "$W/m2-b1.err" "$PROJ" \
    env ASTER_KEY_DIR="$ASTER_KEY_DIR" ASTER_DAEMON=1 "$ASTER_BIN" build --jobs 1
[ "$(cat "$W/m2-b1.rc")" = 0 ] || fail "M2 first build failed (see $W/m2-b1.err)"
sha_file "$PROJ/build/rmem.apk" > "$W/m2-b1.prod"
sleep 2
"$ASTER_BIN" serve status --project "$PROJ" > "$W/m2-status.log" 2>&1
grep -q 'memory: degraded (resident ' "$W/m2-status.log" ||
    fail "M2 status did not show degraded (see $W/m2-status.log)"
grep -q 'memory degrade:' "$W/daemon-m2.log" ||
    fail "M2 daemon log has no degrade line (see $W/daemon-m2.log)"
# No-change build: the fast path must still hit under the degrade latch.
run_logged "$W/m2-b2.rc" "$W/m2-b2.out" "$W/m2-b2.err" "$PROJ" \
    env ASTER_KEY_DIR="$ASTER_KEY_DIR" ASTER_DAEMON=1 "$ASTER_BIN" build --jobs 1
[ "$(cat "$W/m2-b2.rc")" = 0 ] || fail "M2 second build failed (see $W/m2-b2.err)"
grep -q '(0 compiled, 4 reused)' "$W/m2-b2.out" ||
    fail "M2 fast path did not hit after degrade (see $W/m2-b2.out)"
grep -q 'build: fast-path hit' "$W/daemon-m2.log" ||
    fail "M2 daemon log has no fast-path hit (see $W/daemon-m2.log)"
sha_file "$PROJ/build/rmem.apk" > "$W/m2-b2.prod"
cmp -s "$W/m2-b1.prod" "$W/m2-b2.prod" ||
    fail "M2 APK changed across the fast-path build"
ok "M2 degrade trips; fast path still hits"
stop_daemon "$ASTER_BIN" "$PROJ"

echo "[M3] refuse triggers (thresholds pressed: degrade 1 MB, refuse 2 MB)"
start_daemon "$ASTER_BIN" "$PROJ" "$SOCK_PROJ" "$W/daemon-m3.log" \
    ASTER_TEST_DAEMON_MEM_DEGRADE_MB=1 ASTER_TEST_DAEMON_MEM_REFUSE_MB=2
run_logged "$W/m3-b1.rc" "$W/m3-b1.out" "$W/m3-b1.err" "$PROJ" \
    env ASTER_KEY_DIR="$ASTER_KEY_DIR" ASTER_DAEMON=1 "$ASTER_BIN" build --jobs 1
[ "$(cat "$W/m3-b1.rc")" = 0 ] || fail "M3 first build failed (see $W/m3-b1.err)"
sleep 2
"$ASTER_BIN" serve status --project "$PROJ" > "$W/m3-status.log" 2>&1
grep -q 'memory: refused (resident ' "$W/m3-status.log" ||
    fail "M3 status did not show refused (see $W/m3-status.log)"
grep -q 'memory refuse:' "$W/daemon-m3.log" ||
    fail "M3 daemon log has no refuse line (see $W/daemon-m3.log)"
# The next build is refused by the daemon; the client cold-runs
# (verbose, so the daemon's error text is printed) to a correct APK.
run_logged "$W/m3-b2.rc" "$W/m3-b2.out" "$W/m3-b2.err" "$PROJ" \
    env ASTER_KEY_DIR="$ASTER_KEY_DIR" ASTER_DAEMON=1 "$ASTER_BIN" build --jobs 1 --verbose
[ "$(cat "$W/m3-b2.rc")" = 0 ] || fail "M3 second build failed (see $W/m3-b2.err)"
grep -q 'resident memory limit exceeded' "$W/m3-b2.out" "$W/m3-b2.err" ||
    fail "M3 client did not report the daemon refusal (see $W/m3-b2.out|err)"
sha_file "$PROJ/build/rmem.apk" > "$W/m3-b2.prod"
cmp -s "$W/m1-cold.prod" "$W/m3-b2.prod" ||
    fail "M3 cold-run product differs from the cold twin"
"$ASTER_BIN" serve status --project "$PROJ" > "$W/m3-status2.log" 2>&1
grep -q 'memory: refused' "$W/m3-status2.log" ||
    fail "M3 daemon did not stay refused (see $W/m3-status2.log)"
# Complete through the refused daemon still works (it refreshes parses
# on demand and is not gated by the build latch).
"$ASTER_BIN" pack --src-dir "$ROOT/stdlib" --out "$W/pkg" > /dev/null 2>&1 ||
    fail "M3 aster pack failed"
printf '取' > "$W/m3-stdin.ast"
"$ASTER_BIN" complete --format json --cursor 1:2 --stdin "$W/pkg" "$PROJ/src/main.ast" \
    < "$W/m3-stdin.ast" > "$W/m3-complete.json" 2> "$W/m3-complete.err" ||
    fail "M3 complete failed through the refused daemon (see $W/m3-complete.err)"
[ -s "$W/m3-complete.json" ] || fail "M3 complete returned empty output"
grep -qE '取一|取二' "$W/m3-complete.json" ||
    fail "M3 complete lost the project symbols (see $W/m3-complete.json)"
grep -q 'complete: .*main.ast @1:2' "$W/daemon-m3.log" ||
    fail "M3 complete did not go through the daemon (see $W/daemon-m3.log)"
ok "M3 refuse trips; client cold-runs; complete still works"
stop_daemon "$ASTER_BIN" "$PROJ"

echo "[M4] --no-registry-sharing under the degrade latch"
start_daemon "$ASTER_BIN" "$PROJ" "$SOCK_PROJ" "$W/daemon-m4.log" \
    ASTER_TEST_DAEMON_MEM_DEGRADE_MB=1 ASTER_TEST_DAEMON_MEM_REFUSE_MB=10000
run_logged "$W/m4-b1.rc" "$W/m4-b1.out" "$W/m4-b1.err" "$PROJ" \
    env ASTER_KEY_DIR="$ASTER_KEY_DIR" ASTER_DAEMON=1 "$ASTER_BIN" build --jobs 1
[ "$(cat "$W/m4-b1.rc")" = 0 ] || fail "M4 first build failed (see $W/m4-b1.err)"
sleep 2
grep -q 'memory degrade:' "$W/daemon-m4.log" ||
    fail "M4 daemon did not degrade (see $W/daemon-m4.log)"
# Change one source (comment only) in both twins, then build the
# degraded daemon with the escape hatch and compare with cold.
printf '\n// 注释改动\n' >> "$PROJ/src/extra1.ast"
printf '\n// 注释改动\n' >> "$TWIN/src/extra1.ast"
run_logged "$W/m4-b2.rc" "$W/m4-b2.out" "$W/m4-b2.err" "$PROJ" \
    env ASTER_KEY_DIR="$ASTER_KEY_DIR" ASTER_DAEMON=1 "$ASTER_BIN" build --jobs 1 --no-registry-sharing
[ "$(cat "$W/m4-b2.rc")" = 0 ] || fail "M4 escape-hatch build failed (see $W/m4-b2.err)"
sha_file "$PROJ/build/rmem.apk" > "$W/m4-b2.prod"
# shellcheck disable=SC2086
run_logged "$W/m4-cold.rc" "$W/m4-cold.out" "$W/m4-cold.err" "$TWIN" \
    env ASTER_KEY_DIR="$ASTER_KEY_DIR" "$COLD_BIN" build --jobs 1 $COLD_FLAGS --no-daemon
[ "$(cat "$W/m4-cold.rc")" = 0 ] || fail "M4 cold build failed (see $W/m4-cold.err)"
sha_file "$TWIN/build/rmem.apk" > "$W/m4-cold.prod"
cmp -s "$W/m4-b2.prod" "$W/m4-cold.prod" ||
    fail "M4 escape-hatch product differs from cold"
"$ASTER_BIN" serve status --project "$PROJ" > "$W/m4-status.log" 2>&1
grep -q 'memory: degraded' "$W/m4-status.log" ||
    fail "M4 daemon did not stay degraded (see $W/m4-status.log)"
ok "M4 escape hatch under degrade == cold"

echo "[M5] config drift resets the latch"
DEGRADE_BEFORE=$(grep -c 'memory degrade:' "$W/daemon-m4.log")
# New source + aster.proj edit: the project hash moves, the daemon
# clears its resident state and the latches with it.
cat > "$PROJ/src/extra3.ast" <<'SRC'
变量 备用三: 整数 = 3
方法 取三(): 整数
    返回 备用三
结束 方法
SRC
printf 'src/extra3.ast\n' >> "$PROJ/aster.proj"
run_logged "$W/m5-b1.rc" "$W/m5-b1.out" "$W/m5-b1.err" "$PROJ" \
    env ASTER_KEY_DIR="$ASTER_KEY_DIR" ASTER_DAEMON=1 "$ASTER_BIN" build --jobs 1
[ "$(cat "$W/m5-b1.rc")" = 0 ] || fail "M5 post-drift build failed (see $W/m5-b1.err)"
sleep 2
DEGRADE_AFTER=$(grep -c 'memory degrade:' "$W/daemon-m4.log")
[ "$DEGRADE_AFTER" -gt "$DEGRADE_BEFORE" ] ||
    fail "M5 degrade did not re-trip after drift ($DEGRADE_BEFORE -> $DEGRADE_AFTER)"
"$ASTER_BIN" serve status --project "$PROJ" > "$W/m5-status.log" 2>&1
grep -q 'memory: degraded' "$W/m5-status.log" ||
    fail "M5 status did not show degraded after drift (see $W/m5-status.log)"
ok "M5 drift resets the latch; degrade re-trips"
stop_daemon "$ASTER_BIN" "$PROJ"

trap - EXIT
stop_all
echo "PASS: registry-memory-checks: $PASS_N cases"
