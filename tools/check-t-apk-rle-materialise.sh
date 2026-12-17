#!/bin/sh
# RLE run encoding for bootstrap materialise (2026-12-17):
# src/common/rle_runs.h encodes a dense array as uniform runs
# (value + length) plus a sparse exception overlay. The real
# consumer is bootstrapSnapshotMaterialise: the live-state array
# (0 dead / 1 live / 2 extern stub, functions then globals) is
# encoded once and slot generation walks uniform segments --
# a dead function segment is skipped in O(1), live function and
# global segments emit their slots with the segment's value
# deciding the weight formula once, split at the fn/gl boundary
# where the semantics change. Slot order, outIndex and weight
# must match the old per-item scan exactly, so packages are
# byte-identical to cold, --no-cache and the pre-RLE binary,
# v1+v2+v3 signing and default events untouched. Run/item
# counts are reported only under ASTER_BOOTSTRAP_DEBUG.
# Old-fail: a pre-RLE binary has no src/common/rle_runs.h (the
# unit test below does not compile against its tree) and prints
# no "bootstrap rle:" line under ASTER_BOOTSTRAP_DEBUG, while
# producing the same APK bytes.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-rle-materialise.XXXXXX")
cleanup() { rm -rf "$WORK"; }
trap cleanup EXIT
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
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

# --- 1. structure unit test -----------------------------------
cat > "$WORK/rle_unit.cpp" <<'EOF'
#include <cstdio>
#include <stdexcept>
#include <vector>
#include "common/rle_runs.h"

static int failures = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                 \
        }                                                               \
    } while (0)

using aster::RleRuns;

static std::vector<RleRuns<char>::Segment> segments(
        const RleRuns<char>& r) {
    std::vector<RleRuns<char>::Segment> out;
    r.forEachSegment(
        [&](const RleRuns<char>::Segment& s) { out.push_back(s); });
    return out;
}

int main() {
    // Empty.
    {
        RleRuns<char> r;
        CHECK(r.empty() && r.size() == 0 && r.runCount() == 0);
        CHECK(r.segmentCount() == 0 && r.expand().empty());
        bool threw = false;
        try { (void)r.at(0); }
        catch (const std::out_of_range&) { threw = true; }
        CHECK(threw);
        r.appendRun(5, 0);  // zero length is a no-op
        CHECK(r.empty());
    }
    // Single element and one long uniform stretch.
    {
        std::vector<char> one = {2};
        auto r = RleRuns<char>::fromVector(one);
        CHECK(r.size() == 1 && r.runCount() == 1 && r.at(0) == 2);
        std::vector<char> flat(1000, 7);
        auto f = RleRuns<char>::fromVector(flat);
        CHECK(f.runCount() == 1);
        CHECK(f.runs()[0].begin == 0 && f.runs()[0].length == 1000);
        CHECK(f.at(0) == 7 && f.at(999) == 7);
        CHECK(f.expand() == flat);
    }
    // Mixed build: run shape, index lookup at boundaries.
    {
        std::vector<char> v = {0, 0, 0, 1, 1, 2, 0};
        auto r = RleRuns<char>::fromVector(v);
        CHECK(r.runCount() == 4);
        CHECK(r.runs()[0] == (RleRuns<char>::Run{0, 0, 3}));
        CHECK(r.runs()[1] == (RleRuns<char>::Run{1, 3, 2}));
        CHECK(r.runs()[2] == (RleRuns<char>::Run{2, 5, 1}));
        CHECK(r.runs()[3] == (RleRuns<char>::Run{0, 6, 1}));
        for (std::size_t i = 0; i < v.size(); i++)
            CHECK(r.at(i) == v[i]);
        CHECK(r.runAt(2).begin == 0 && r.runAt(3).begin == 3);
        CHECK(r.runAt(6).value == 0);
        CHECK(segments(r).size() == 4);
        CHECK(r.expand() == v);
        bool threw = false;
        try { (void)r.at(v.size()); }
        catch (const std::out_of_range&) { threw = true; }
        CHECK(threw);
    }
    // Alternating values: no compression, still exact.
    {
        std::vector<char> v;
        for (int i = 0; i < 64; i++) v.push_back(char(i & 1));
        auto r = RleRuns<char>::fromVector(v);
        CHECK(r.runCount() == v.size());
        CHECK(r.expand() == v);
    }
    // appendRun merges into the tail only on equal value.
    {
        RleRuns<char> r;
        r.appendRun(0, 10);
        r.appendRun(0, 5);
        CHECK(r.runCount() == 1 && r.size() == 15);
        r.appendRun(1, 3);
        r.appendRun(1, 0);
        r.appendRun(0, 2);
        CHECK(r.runCount() == 3 && r.size() == 20);
        CHECK(r.at(14) == 0 && r.at(15) == 1 && r.at(17) == 1);
        CHECK(r.at(18) == 0 && r.at(19) == 0);
    }
    // concat merges the boundary run and shifts exceptions.
    {
        auto a = RleRuns<char>::fromVector({0, 0, 1, 1});
        auto b = RleRuns<char>::fromVector({1, 1, 1, 2});
        b.setException(3, 9);
        auto c = RleRuns<char>::concat(a, b);
        CHECK(c.size() == 8 && c.runCount() == 3);
        CHECK(c.runs()[1] == (RleRuns<char>::Run{1, 2, 5}));
        CHECK(c.at(7) == 9 && c.baseAt(7) == 2);
        CHECK(c.exceptionCount() == 1);
        CHECK(RleRuns<char>::concat(RleRuns<char>(), a) == a);
        CHECK(RleRuns<char>::concat(a, RleRuns<char>()) == a);
        // append() is the in-place form of the same merge.
        RleRuns<char> d = a;
        d.append(b);
        CHECK(d == c);
    }
    // Exceptions: split, update, coalesce, remove.
    {
        std::vector<char> v = {0, 0, 0, 0, 1, 1};
        auto r = RleRuns<char>::fromVector(v);
        r.setException(1, 2);
        CHECK(r.at(1) == 2 && r.baseAt(1) == 0);
        CHECK(r.hasException(1) && !r.hasException(2));
        auto segs = segments(r);
        CHECK(segs.size() == 4);  // 0 | 2 | 0,0 | 1,1
        CHECK(segs[1] == (RleRuns<char>::Segment{2, 1, 1}));
        // Updating an existing exception keeps one entry.
        r.setException(1, 3);
        CHECK(r.at(1) == 3 && r.exceptionCount() == 1);
        // Exception matching the next run coalesces with it.
        r.setException(3, 1);
        segs = segments(r);
        CHECK(segs.size() == 4);  // 0 | 3 | 0 | 1,1,1
        CHECK(segs[3] == (RleRuns<char>::Segment{1, 3, 3}));
        // Consecutive equal exceptions coalesce too.
        r.setException(1, 1);
        r.setException(2, 1);
        segs = segments(r);
        CHECK(segs.size() == 2);  // 0 | 1 x5
        CHECK(segs[1] == (RleRuns<char>::Segment{1, 1, 5}));
        CHECK(r.expand() ==
              std::vector<char>({0, 1, 1, 1, 1, 1}));
        // Setting back to the base value removes the exception.
        r.setException(1, 0);
        CHECK(!r.hasException(1));
        CHECK(r.clearException(2));
        CHECK(!r.clearException(2));
        r.setException(3, 0);
        CHECK(r.exceptionCount() == 0);
        CHECK(r.expand() == v);
        // Exceptions at both ends.
        r.setException(0, 9);
        r.setException(5, 9);
        CHECK(r.at(0) == 9 && r.at(5) == 9);
        CHECK(segments(r).size() == 4);  // 9 | 0,0,0 | 1 | 9
        bool threw = false;
        try { r.setException(6, 1); }
        catch (const std::out_of_range&) { threw = true; }
        CHECK(threw);
    }
    // Property check against a dense model: deterministic
    // pseudo-random array + exceptions; expand/at/segments must
    // match the model and segments must be maximal.
    {
        std::vector<char> model;
        unsigned state = 12345;
        auto next = [&]() {
            state = state * 1103515245u + 12345u;
            return (state >> 16) & 0x7fff;
        };
        for (int i = 0; i < 5000; i++) {
            // Mostly uniform stretches, like the live array.
            char v = (next() % 8 == 0) ? char(next() % 3)
                                        : (model.empty()
                                               ? char(0)
                                               : model.back());
            model.push_back(v);
        }
        auto r = RleRuns<char>::fromVector(model);
        for (int k = 0; k < 200; k++) {
            std::size_t i = next() % model.size();
            char v = char(next() % 3);
            r.setException(i, v);
            model[i] = v;
        }
        CHECK(r.expand() == model);
        for (std::size_t i = 0; i < model.size(); i += 37)
            CHECK(r.at(i) == model[i]);
        auto segs = segments(r);
        std::size_t covered = 0;
        for (std::size_t i = 0; i < segs.size(); i++) {
            CHECK(segs[i].begin == covered);
            CHECK(segs[i].length > 0);
            if (i > 0) CHECK(segs[i].value != segs[i - 1].value);
            covered += segs[i].length;
        }
        CHECK(covered == model.size());
        // Segments are exactly a fresh build's runs.
        CHECK(segs.size() ==
              RleRuns<char>::fromVector(model).runCount());
        CHECK(r.runCount() < model.size() / 4);
    }
    if (failures) {
        std::printf("rle unit: %d failures\n", failures);
        return 1;
    }
    std::printf("rle unit: all checks pass\n");
    return 0;
}
EOF
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -Isrc \
    "$WORK/rle_unit.cpp" -o "$WORK/rle_unit" \
    || fail "rle unit test does not compile"
"$WORK/rle_unit" || fail "rle unit test"
pass "rle_runs.h structure: build/merge/lookup/exceptions/boundaries"

# --- 2. template fixture through materialise ------------------
# Same shape as check-t-apk-incr-bootstrap: one @code leaf class
# + the window, so the bootstrap segment (162 functions + 332
# globals on this fixture) materialises from its snapshot.
cat > "$WORK/leaf.t" <<'EOF'
包名 示例.引导探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.引导探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
build() { # build <bin> <extra-flags> <out.apk> <log>
    "$1" build-t-apk --carrier activity $2 \
        --package com.example.bootstrap_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" -o "$3" > "$4" 2>&1 \
        || { cat "$4"; fail "build $3"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }

build "$ASTER" "--cache-dir $WORK/cache" "$WORK/cold.apk" "$WORK/cold.out"
if grep -q "cache bootstrap hit" "$WORK/cold.out"; then
    fail "cold build unexpectedly hit bootstrap cache"
fi
# Hot build with debug stats: run count must be far below item
# count, and the segmented subset line must still appear.
ASTER_BOOTSTRAP_DEBUG=1 build "$ASTER" "--cache-dir $WORK/cache" \
    "$WORK/hot.apk" "$WORK/hot.out"
python3 - "$WORK/hot.out" <<'PY' || fail "no sane bootstrap rle stats in hot log"
import re, sys
text = open(sys.argv[1], encoding="utf-8", errors="replace").read()
m = re.search(r"bootstrap rle: items=(\d+) runs=(\d+) segments=(\d+) "
              r"exceptions=(\d+) slots=(\d+) dead-fn-skipped=(\d+)", text)
assert m, "no bootstrap rle line"
items, runs, segs, exc, slots, skipped = map(int, m.groups())
assert items > 100, items
assert 0 < runs < items // 4, (runs, items)
assert segs >= runs, m.groups()
# Extern stubs (live == 2) ride as exceptions; this fixture
# has none, so segments are exactly the base runs. The
# exception path itself is covered by the unit test above.
assert exc == 0 and segs == runs, m.groups()
assert 0 < slots < items, (slots, items)
assert skipped > 0, skipped
# Every item either emits a slot or is a skipped dead fn.
assert slots + skipped == items, m.groups()
print(f"bootstrap rle: items={items} runs={runs} segments={segs} "
      f"exceptions={exc} slots={slots} dead-fn-skipped={skipped}")
PY
grep -q "cache bootstrap hit (segmented" "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build not a segmented hit"; }
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/hot.apk")" ] \
    || fail "hot APK differs from cold APK"
# Normal output stays clean: no stats without the debug env.
build "$ASTER" "--cache-dir $WORK/cache" "$WORK/hot2.apk" "$WORK/hot2.out"
if grep -q "bootstrap rle" "$WORK/hot2.out"; then
    fail "rle stats leaked into normal output"
fi
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/hot2.apk")" ] \
    || fail "second hot APK differs from cold APK"
build "$ASTER" "--no-cache" "$WORK/nocache.apk" "$WORK/nocache.out"
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/nocache.apk")" ] \
    || fail "--no-cache APK differs from cached APK"
"$ASTER" verify-t-apk "$WORK/hot.apk" > "$WORK/hot.verify" 2>&1 \
    || { cat "$WORK/hot.verify"; fail "hot APK verify"; }
pass "template hot materialise via runs: bytes match cold/--no-cache, verify PASS"

# Inspection mode keeps everything: the whole segment is live,
# so slot generation walks a few long uniform segments.
ASTER_BOOTSTRAP_DEBUG=1 build "$ASTER" \
    "--cache-dir $WORK/cache --no-gc-sections" \
    "$WORK/full.apk" "$WORK/full.out"
python3 - "$WORK/full.out" <<'PY' || fail "no-gc-sections rle stats wrong"
import re, sys
text = open(sys.argv[1], encoding="utf-8", errors="replace").read()
m = re.search(r"bootstrap rle: items=(\d+) runs=(\d+) segments=(\d+) "
              r"exceptions=(\d+) slots=(\d+) dead-fn-skipped=(\d+)", text)
assert m, "no bootstrap rle line"
items, runs, segs, exc, slots, skipped = map(int, m.groups())
assert slots == items and skipped == 0, m.groups()
# Whole segment live: one uniform run, one segment.
assert runs == 1 and segs == 1 and exc == 0, m.groups()
print(f"no-gc bootstrap rle: items={items} runs={runs} slots={slots}")
PY
build "$ASTER" "--no-cache --no-gc-sections" \
    "$WORK/full-nocache.apk" "$WORK/full-nocache.out"
[ "$(sha "$WORK/full.apk")" = "$(sha "$WORK/full-nocache.apk")" ] \
    || fail "no-gc-sections cached APK differs from --no-cache APK"
pass "--no-gc-sections: whole segment via uniform segments, bytes match"

# --- 3. old binary: same bytes, no rle line (old-fail) --------
if [ -n "${ASTER_OLD:-}" ]; then
    build "$ASTER_OLD" "--cache-dir $WORK/cache-old" \
        "$WORK/old-cold.apk" "$WORK/old-cold.out"
    ASTER_BOOTSTRAP_DEBUG=1 build "$ASTER_OLD" \
        "--cache-dir $WORK/cache-old" \
        "$WORK/old-hot.apk" "$WORK/old-hot.out"
    [ "$(sha "$WORK/old-cold.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "old cold APK differs from new cold APK"
    [ "$(sha "$WORK/old-hot.apk")" = "$(sha "$WORK/hot.apk")" ] \
        || fail "old hot APK differs from new hot APK"
    if grep -q "bootstrap rle" "$WORK/old-hot.out"; then
        echo "SKIP: ASTER_OLD already has rle stats; old-fail N/A"
    else
        pass "old-fail: pre-RLE binary prints no rle stats, bytes identical"
    fi
    pass "template APK byte-identical to old binary (cold + hot)"
fi
echo "ALL PASS check-t-apk-rle-materialise"
