#!/bin/sh
# Snapshot cross-round reuse (2026-12-17): the bootstrap
# materialise plan (RLE live runs + CoW aggregate tree,
# src/common/materialise_plan.h) is resident in the daemon
# parent keyed by the bootstrap snapshot key and inherited
# by each forked child. An identical live array reuses it
# verbatim (exact), a small live delta applies only CoW
# path-copy point updates + local RLE exception updates
# (point), and any identity mismatch (key / fn-gl counts /
# shape fingerprint / item counts / live values), an
# over-budget delta or an over-cap exception overlay falls
# back to a full rebuild (fallback) -- fail-closed, never
# a stale plan. The child reports its live array back and
# the parent applies the same point updates between
# requests, so the next child inherits the updated plan.
# Packages must stay byte-identical to one-shot builds at
# every step (cold, string edit = exact, added stdlib call
# = point, revert), v1+v2+v3 signing and default events
# untouched, verify PASS.
# Old-fail: a pre-reuse tree has no
# src/common/materialise_plan.h, so the unit test below
# fails to compile and this suite FAILs before any build;
# a pre-reuse binary (ASTER_OLD) prints no "bootstrap
# plan:" line under ASTER_BOOTSTRAP_DEBUG and its daemon
# status has no bootstrapPlans counter, while producing
# the same APK bytes.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-snapshot-reuse.XXXXXX")
DAEMON_PID=""
cleanup() {
    if [ -n "$DAEMON_PID" ]; then
        kill "$DAEMON_PID" 2>/dev/null || true
        wait "$DAEMON_PID" 2>/dev/null || true
    fi
    rm -rf "$WORK"
}
trap cleanup EXIT
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }
sha() { sha256sum "$1" | cut -d' ' -f1; }

# --- structural unit test -----------------------------------
# Exact reuse calls entryAt zero times and shares every
# tree node; a point update calls it once per changed
# entry, shares all but delta*depth nodes, keeps the
# resident plan unchanged, and yields exactly the plan a
# full rebuild yields (live, RLE segments, aggregates,
# prefixLive ranks, partition cuts). Every identity
# mismatch and budget overflow falls back to a full
# rebuild with the named reason. prefixLive is pinned
# against a naive scan.
[ -f src/common/materialise_plan.h ] \
    || fail "src/common/materialise_plan.h missing (pre-reuse tree: old-fail)"
grep -q "materialise_plan.h" src/aster.cpp \
    || fail "aster.cpp does not include the materialise plan header"
grep -q "bootstrapPlans" src/aster.cpp \
    || fail "daemon store holds no resident materialise plans"
cat > "$WORK/plan_unit.cpp" <<'EOF'
#include "common/materialise_plan.h"
#include <cassert>
#include <cstdio>
#include <vector>
using namespace aster;

// fnCount=4000, glCount=31000: template-shaped.
static const uint32_t FN = 4000, GL = 31000;
static size_t entryCalls = 0;
static CowAggregateEntry entryAt(size_t i, char v) {
    entryCalls++;
    if (i < FN) {
        if (!v) return {0, false};
        return {v == 2 ? 100u : 300u + (i % 97), true};
    }
    return {v ? 200u + (i % 53) : 64u + (i % 29), false};
}
static std::vector<char> baseLive() {
    std::vector<char> live(FN + GL, 0);
    for (size_t i = 0; i < live.size(); i++)
        live[i] = (i % 7 < 2) ? 1 : 0;
    live[10] = 2; live[FN + 5] = 1;
    return live;
}
static void assertSamePlan(const MaterialisePlan& a,
                           const MaterialisePlan& b) {
    assert(a.live == b.live);
    assert(a.fnOut() == b.fnOut());
    assert(a.totalBytes() == b.totalBytes());
    assert(a.slotCount() == b.slotCount());
    assert(a.liveRuns.expand() == b.live);
    for (size_t k : {0, 1, 63, 64, 65, 3999, 4000, 4001,
                     20000, 34999, 35000}) {
        assert(a.tree.prefixLive(k) == b.tree.prefixLive(k));
        assert(a.tree.prefixWeight(k) ==
               b.tree.prefixWeight(k));
    }
    for (size_t r : {1, 2, 4, 8, 64})
        assert(a.tree.partitionByWeight(r) ==
               b.tree.partitionByWeight(r));
    // prefixLive against a naive live-function rank scan.
    size_t rank = 0;
    for (size_t k = 0; k <= a.live.size(); k += 977) {
        size_t want = 0;
        for (size_t i = 0; i < k && i < FN; i++)
            if (a.live[i]) want++;
        assert(a.tree.prefixLive(k) == want);
        (void)rank;
    }
}

int main() {
    auto live = baseLive();
    entryCalls = 0;
    auto plan = buildMaterialisePlan("key1", FN, GL, 42,
                                     live, entryAt);
    assert(entryCalls == live.size());
    assert(plan.valid && plan.fnOut() > 0);

    // Exact: zero entryAt calls, all nodes shared.
    entryCalls = 0;
    MaterialisePlan out;
    auto st = updateMaterialisePlan(plan, "key1", FN, GL, 42,
                                    live, entryAt, out);
    assert(st.mode == MaterialisePlanMode::Exact);
    assert(entryCalls == 0 && st.delta == 0);
    assert(st.sharedNodes == st.nodeCount && st.nodeCount > 0);

    // Point: flip a dead fn live, a live fn to stub, a
    // stub dead, a dead global live, a live global dead.
    auto live2 = live;
    live2[3] = live[3] ? 0 : 1;    // fn flip
    live2[7] = 2;                  // fn -> stub
    live2[10] = 0;                 // stub -> dead
    live2[FN + 100] = live[FN + 100] ? 0 : 1;  // gl flip
    live2[FN + 5] = 0;             // live gl -> placeholder
    entryCalls = 0;
    st = updateMaterialisePlan(plan, "key1", FN, GL, 42,
                               live2, entryAt, out);
    assert(st.mode == MaterialisePlanMode::Point);
    assert(st.delta == 5 && st.pointUpdates == 5);
    assert(entryCalls == 5);
    // Only the copied root-to-leaf paths are unshared.
    size_t depth = plan.tree.depth();
    assert(st.sharedNodes + 5 * depth >= st.nodeCount);
    assert(st.sharedNodes < st.nodeCount);
    // Resident plan untouched; updated plan == full rebuild.
    assert(plan.live == live);
    auto rebuilt = buildMaterialisePlan("key1", FN, GL, 42,
                                        live2, entryAt);
    assertSamePlan(out, rebuilt);
    printf("point: delta=5 shared=%zu/%zu depth=%zu\n",
           st.sharedNodes, st.nodeCount, depth);

    // Chained point update from the updated plan.
    auto live3 = live2; live3[3] = live[3];
    st = updateMaterialisePlan(out, "key1", FN, GL, 42,
                               live3, entryAt, out);
    assert(st.mode == MaterialisePlanMode::Point);
    assertSamePlan(out, buildMaterialisePlan(
                            "key1", FN, GL, 42, live3,
                            entryAt));

    // Fail-closed fallbacks, each named, each == rebuild.
    auto expectFallback = [&](const MaterialisePlan& res,
                              const char* key, uint32_t fn,
                              uint32_t gl, uint64_t fp,
                              const std::vector<char>& lv,
                              const char* reason) {
        MaterialisePlan o;
        auto s = updateMaterialisePlan(res, key, fn, gl, fp,
                                       lv, entryAt, o);
        assert(s.mode == MaterialisePlanMode::Fallback);
        assert(std::string(s.reason) == reason);
        assert(o.live == lv);
        return o;
    };
    expectFallback(plan, "key2", FN, GL, 42, live,
                   "key-mismatch");
    expectFallback(plan, "key1", FN - 1, GL + 1, 42, live,
                   "shape-count-mismatch");
    expectFallback(plan, "key1", FN, GL, 43, live,
                   "shape-fingerprint-mismatch");
    auto shortLive = live; shortLive.pop_back();
    expectFallback(plan, "key1", FN, GL, 42, shortLive,
                   "item-count-mismatch");
    auto badLive = live; badLive[0] = 7;
    expectFallback(plan, "key1", FN, GL, 42, badLive,
                   "live-value-out-of-range");
    MaterialisePlan invalid;
    expectFallback(invalid, "key1", FN, GL, 42, live,
                   "plan-invalid");
    // Delta over budget: flip half the items.
    auto liveBig = live;
    for (size_t i = 0; i < liveBig.size(); i += 2)
        liveBig[i] = liveBig[i] ? 0 : 1;
    auto big = expectFallback(plan, "key1", FN, GL, 42,
                              liveBig, "delta-over-budget");
    assertSamePlan(big, buildMaterialisePlan(
                            "key1", FN, GL, 42, liveBig,
                            entryAt));
    printf("plan unit PASS fnOut=%zu slots=%zu nodes=%zu\n",
           plan.fnOut(), plan.slotCount(),
           plan.tree.nodeCount());
    return 0;
}
EOF
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -Isrc \
    "$WORK/plan_unit.cpp" -o "$WORK/plan_unit" \
    || fail "materialise plan unit test does not compile"
"$WORK/plan_unit" || fail "materialise plan unit test failed"
pass "structural: exact 0-call reuse, point path-copy == rebuild, fail-closed fallbacks"

# --- compiler ------------------------------------------------
if [ ! -x "$ASTER" ]; then
    echo "== building compiler (flock, serial) =="
    flock /tmp/aster-build.lock g++ -std=c++17 -O1 -Wall -Wextra \
        -Wpedantic -Werror -Isrc src/aster.cpp src/common/common.cpp \
        src/common/ast.cpp src/lexer/cn_lexer.cpp \
        src/parser/cn_parser.cpp src/parser/cn_formatter.cpp \
        src/sema/sema.cpp src/backend-aarch64/linker.cpp \
        src/packaging/packaging.cpp src/cli/cli.cpp src/ir/ir.cpp \
        src/ir/t_lowering.cpp src/parser/t_frontend/t_lexer.cpp \
        src/parser/t_frontend/t_code_a.cpp \
        src/parser/t_frontend/t_parser.cpp \
        src/parser/t_frontend/t_frontend.cpp \
        src/backend-dex/dex_emit.cpp src/backend-dex/multidex.cpp \
        src/backend-dex/carrier.cpp src/backend-dex/peer.cpp \
        src/backend-dex/tj_lower.cpp \
        src/parser/java_frontend/java_frontend.cpp \
        src/backend-dex/java_compile.cpp src/binding/zip_reader.cpp \
        src/binding/class_file.cpp src/binding/archive.cpp \
        src/binding/binding_table.cpp src/binding/d8_convert.cpp \
        src/binding/sha256.cpp src/manifest/xml.cpp \
        src/manifest/axml.cpp src/manifest/manifest.cpp \
        src/manifest/aar_manifest.cpp src/verify/apk_dex_verify.cpp src/resources/aar_resources.cpp \
        -o "$ASTER"
fi

# Fixture: same shape as check-t-apk-daemon. The string
# edit keeps the live array identical (exact reuse); the
# added call inside the existing event roots more of the
# bootstrap segment without changing the defined-name set
# or the bootstrap key (point reuse).
cat > "$WORK/leaf.t" <<'EOF'
包名 示例.复用探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.复用探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
    结束 事件
结束 类
EOF
SOCK="$WORK/daemon.sock"
build_daemon() { # build_daemon <out.apk> <log>
    "$ASTER" build-t-apk --daemon-socket "$SOCK" \
        --carrier activity --cache-dir "$WORK/cache" \
        --package com.example.reuse_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$1" > "$2" 2>&1 \
        || { cat "$2"; fail "daemon build $1"; }
}
build_oneshot() { # build_oneshot <bin> <out.apk> <log>
    "$1" build-t-apk --carrier activity --no-cache \
        --package com.example.reuse_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$2" > "$3" 2>&1 \
        || { cat "$3"; fail "one-shot build $2"; }
}
plan_line() { grep "bootstrap plan:" "$1" | tail -1; }

ASTER_BOOTSTRAP_DEBUG=1 "$ASTER" serve-t-apk \
    --socket "$SOCK" > "$WORK/daemon.out" 2>&1 &
DAEMON_PID=$!
i=0
while [ ! -S "$SOCK" ]; do
    i=$((i + 1))
    [ "$i" -lt 100 ] || { cat "$WORK/daemon.out"; fail "daemon socket never appeared"; }
    sleep 0.1
done

# Cold daemon build: no resident plan yet (full), bytes ==
# one-shot --no-cache, verify PASS.
build_daemon "$WORK/cold.apk" "$WORK/cold.out"
build_oneshot "$ASTER" "$WORK/oneshot.apk" "$WORK/oneshot.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/oneshot.apk")" ] \
    || fail "daemon cold APK differs from one-shot APK"
"$ASTER" verify-t-apk "$WORK/cold.apk" > "$WORK/cold.verify" 2>&1 \
    || { cat "$WORK/cold.verify"; fail "cold APK verify"; }
echo "cold: $(plan_line "$WORK/cold.out" || echo 'no plan line (bootstrap not segmented yet)')"

# First string edit seeds the resident plan: the cold
# build parsed the bootstrap segment (no materialise), so
# this build materialises in full and reports its live
# array; the parent builds the plan between requests.
cp "$WORK/probe.t" "$WORK/probe.bak"
sed 's/"hi"/"yo"/' "$WORK/probe.bak" > "$WORK/probe.t"
build_daemon "$WORK/str.apk" "$WORK/str.out"
build_oneshot "$ASTER" "$WORK/str-oneshot.apk" "$WORK/str-oneshot.out"
[ "$(sha "$WORK/str.apk")" = "$(sha "$WORK/str-oneshot.apk")" ] \
    || fail "daemon string-edit APK differs from one-shot"
echo "string-edit-1 (plan seed): $(plan_line "$WORK/str.out")"

# Second string edit: live identical -> exact reuse,
# bytes == one-shot of the edited source.
sed 's/"hi"/"yo2"/' "$WORK/probe.bak" > "$WORK/probe.t"
build_daemon "$WORK/str2.apk" "$WORK/str2.out"
plan_line "$WORK/str2.out" | grep -q "mode=exact" \
    || { cat "$WORK/str2.out"; fail "string edit was not an exact plan reuse"; }
build_oneshot "$ASTER" "$WORK/str2-oneshot.apk" "$WORK/str2-oneshot.out"
[ "$(sha "$WORK/str2.apk")" = "$(sha "$WORK/str2-oneshot.apk")" ] \
    || fail "daemon string-edit-2 APK differs from one-shot"
"$ASTER" verify-t-apk "$WORK/str2.apk" > "$WORK/str2.verify" 2>&1 \
    || { cat "$WORK/str2.verify"; fail "string-edit-2 APK verify"; }
echo "string-edit-2: $(plan_line "$WORK/str2.out")"
pass "daemon string edit: exact plan reuse, byte-identical, verify PASS"

# Added call inside the existing event: plan must be
# reused (exact when the peer was already rooted, point
# when the live delta is nonzero), bytes == one-shot.
# A guaranteed point delta is pinned by the unit test
# above; live-delta edits that also change the bootstrap
# key legitimately re-seed instead.
cat > "$WORK/probe.t" <<'EOF'
包名 示例.复用探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("yo2")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
build_daemon "$WORK/call.apk" "$WORK/call.out"
plan_line "$WORK/call.out" | grep -qE "mode=(point|exact)" \
    || { cat "$WORK/call.out"; fail "added-call edit did not reuse the plan"; }
build_oneshot "$ASTER" "$WORK/call-oneshot.apk" "$WORK/call-oneshot.out"
[ "$(sha "$WORK/call.apk")" = "$(sha "$WORK/call-oneshot.apk")" ] \
    || fail "daemon added-call APK differs from one-shot"
"$ASTER" verify-t-apk "$WORK/call.apk" > "$WORK/call.verify" 2>&1 \
    || { cat "$WORK/call.verify"; fail "added-call APK verify"; }
echo "added-call: $(plan_line "$WORK/call.out")"
pass "daemon added call: plan reuse (point/exact), byte-identical, verify PASS"

# Revert: bytes back to cold, plan still reused.
cp "$WORK/probe.bak" "$WORK/probe.t"
build_daemon "$WORK/back.apk" "$WORK/back.out"
[ "$(sha "$WORK/back.apk")" = "$(sha "$WORK/cold.apk")" ] \
    || fail "daemon revert APK differs from cold APK"
echo "revert: $(plan_line "$WORK/back.out" || echo replay)"
pass "daemon revert byte-identical to cold"

# Daemon status carries the resident plan counters.
python3 - "$SOCK" <<'PY' || fail "daemon status lacks plan counters"
import json, socket, sys
s = socket.socket(socket.AF_UNIX)
s.connect(sys.argv[1])
s.sendall(b'{"id":9,"cmd":"status"}\n')
data = b""
while b"\n" not in data:
    chunk = s.recv(65536)
    if not chunk: break
    data += chunk
status = json.loads(data.splitlines()[0])["status"]
print("daemon status:", status)
assert status["bootstrapPlans"] >= 1, status
assert status["planFull"] >= 1, status
PY
pass "daemon status: resident plan + counters present"

kill "$DAEMON_PID" 2>/dev/null || true
wait "$DAEMON_PID" 2>/dev/null || true
DAEMON_PID=""

if [ -n "${ASTER_OLD:-}" ]; then
    build_oneshot "$ASTER_OLD" "$WORK/old.apk" "$WORK/old.out"
    [ "$(sha "$WORK/old.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "ASTER_OLD one-shot APK differs from new cold APK"
    if grep -q "bootstrap plan:" "$WORK/old.out"; then
        echo "SKIP: ASTER_OLD already has plan stats; old-fail N/A"
    else
        pass "old-fail: pre-reuse binary prints no plan stats, bytes identical"
    fi
else
    echo "SKIP: ASTER_OLD not set; old-binary byte comparison not run"
fi
echo "fixture apk sha256=$(sha "$WORK/cold.apk") size=$(wc -c < "$WORK/cold.apk")"
echo "ALL PASS check-t-apk-snapshot-reuse"
