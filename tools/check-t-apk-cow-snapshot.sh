#!/bin/sh
# CoW aggregate B-tree snapshot (2026-12-17): the slot
# weights in bootstrapSnapshotMaterialise (live function /
# global span bytes, dead-global placeholder weight) are
# indexed by src/common/cow_aggregate_tree.h -- immutable
# shared_ptr nodes, leaf/internal fanout, per-node
# aggregates (count, weight/byte_len, live count), O(1)
# snapshot (root pointer only), point update copying only
# the root-to-leaf path, and weight order statistics
# (first prefix reaching k bytes / partition points) by
# descending one path. Materialise takes totalBytes from
# the root aggregate and cuts worker ranges with
# partitionByWeight instead of the old linear scan over
# every slot (bulk build is O(slots), so no single-
# partition speedup is claimed; the snapshot is the
# reusable, path-copy-updatable index); the ranges
# reproduce the old scan exactly
# (target = total/ranges, cut when the running sum reaches
# target, target == 0 / zero-weight / weight-at-end
# included -- proof in the header), so packages must stay
# byte-identical, v1+v2+v3 signing and default events
# untouched.
# Old-fail: on a pre-CoW tree src/common/cow_aggregate_tree.h
# does not exist, so the structural unit test below fails
# to compile and this suite FAILs before any build; that
# is the intended old-package failure. ASTER_OLD (a binary
# built from the base commit) additionally pins cold+hot
# fixture bytes, and with ASTER_TEMPLATE_T set to the
# template initial-code .t file, the full-library (79-file
# stdlib-t + template) cold+hot bytes as well.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-apk-cow-snapshot.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }
sha() { sha256sum "$1" | cut -d' ' -f1; }

# --- structural unit test -----------------------------------
# Snapshot isolation, path-copy node sharing (shared ==
# nodes - depth after one point update, all nodes for a
# snapshot), aggregates, at/prefixWeight/firstPrefixAtLeast
# against naive scans, and partitionByWeight against a
# naive reimplementation of the old linear range scan over
# deterministic random weights (zero weights, sparse huge
# weights, target == 0, weight concentrated at the end,
# ranges 0..n+3, fanouts 64/64, 4/3 and 2/2, sizes up to
# the ~35k bootstrap slot count).
[ -f src/common/cow_aggregate_tree.h ] \
    || fail "src/common/cow_aggregate_tree.h missing (pre-CoW tree: old-fail)"
grep -q "cow_aggregate_tree.h" src/aster.cpp \
    || fail "aster.cpp does not include the CoW tree header"
grep -q "partitionByWeight" src/aster.cpp \
    || fail "bootstrapSnapshotMaterialise does not partition via the CoW tree"
cat > "$WORK/cow_unit.cpp" <<'EOF'
#include "common/cow_aggregate_tree.h"
#include <cassert>
#include <cstdio>
#include <vector>
using namespace aster;
static uint64_t rngState = 0x9e3779b97f4a7c15ull;
static uint64_t rnd() { rngState ^= rngState << 13; rngState ^= rngState >> 7; rngState ^= rngState << 17; return rngState; }

static std::vector<std::pair<size_t,size_t>> naivePartition(
        const std::vector<CowAggregateEntry>& e, size_t ranges) {
    uint64_t total = 0; for (auto& x : e) total += x.weight;
    std::vector<std::pair<size_t,size_t>> out;
    uint64_t target = ranges ? total / ranges : 0;
    size_t begin = 0; uint64_t acc = 0;
    for (size_t i = 0; i < e.size(); i++) {
        acc += e[i].weight;
        if (acc >= target && out.size() + 1 < ranges) {
            out.push_back({begin, i + 1}); begin = i + 1; acc = 0;
        }
    }
    out.push_back({begin, e.size()});
    return out;
}

template <size_t LF, size_t IF>
static void checkAll(const std::vector<CowAggregateEntry>& e) {
    auto tree = CowAggregateTree<LF, IF>::build(e);
    uint64_t tw = 0, tl = 0;
    for (auto& x : e) { tw += x.weight; if (x.live) tl++; }
    assert(tree.size() == e.size());
    assert(tree.aggregate().count == e.size());
    assert(tree.aggregate().weight == tw);
    assert(tree.aggregate().live == tl);
    uint64_t pref = 0;
    for (size_t k = 0; k <= e.size(); k++) {
        assert(tree.prefixWeight(k) == pref);
        if (k < e.size()) {
            assert(tree.at(k).weight == e[k].weight);
            assert(tree.at(k).live == e[k].live);
            pref += e[k].weight;
        }
    }
    for (uint64_t th = 0; th <= tw + 2; th += (tw > 500 ? tw / 200 + 1 : 1)) {
        size_t want = static_cast<size_t>(-1);
        uint64_t p = 0;
        if (th == 0) want = 0;
        else for (size_t k = 0; k < e.size(); k++) {
            p += e[k].weight;
            if (p >= th) { want = k + 1; break; }
        }
        assert(tree.firstPrefixAtLeast(th) == want);
    }
    if (e.size() <= 200) {
        for (size_t ranges = 0; ranges <= e.size() + 3; ranges++)
            assert(tree.partitionByWeight(ranges) == naivePartition(e, ranges));
    } else {
        for (size_t ranges : {0,1,2,3,4,7,8,16,64,1000})
            assert(tree.partitionByWeight(ranges) == naivePartition(e, ranges));
        for (size_t ranges : {e.size()/2, e.size(), e.size()+3})
            assert(tree.partitionByWeight(ranges) == naivePartition(e, ranges));
    }
    // snapshot isolation + path-copy sharing
    auto snap = tree.snapshot();
    assert(snap.sharedNodeCount(tree) == tree.nodeCount());
    if (!e.empty()) {
        size_t idx = e.size() / 2;
        auto upd = tree.updated(idx, {e[idx].weight + 1000, !e[idx].live});
        assert(upd.aggregate().weight == tw + 1000);
        assert(tree.aggregate().weight == tw);
        assert(snap.aggregate().weight == tw);
        assert(snap.at(idx).weight == e[idx].weight);
        assert(upd.at(idx).weight == e[idx].weight + 1000);
        // only root-to-leaf path copied
        assert(upd.nodeCount() == tree.nodeCount());
        assert(upd.sharedNodeCount(tree) == tree.nodeCount() - tree.depth());
        // chained update keeps earlier versions intact
        auto upd2 = upd.updated(0, {5, true});
        assert(upd.at(0).weight == e[0].weight || idx == 0);
        assert(tree.aggregate().weight == tw);
        (void)upd2;
    }
}

int main() {
    checkAll<64, 64>({});
    checkAll<64, 64>({{0, false}});
    checkAll<64, 64>({{5, true}});
    checkAll<2, 2>({{0,false},{0,false},{0,true},{7,false}});
    checkAll<3, 2>({{0,false},{0,false},{100,true}});
    checkAll<4, 3>({{1,true},{1,true},{1,true},{1,true},{1,true}});
    for (size_t n : {1,2,3,5,16,63,64,65,127,128,129,1000,4097,35000}) {
        for (int trial = 0; trial < 8; trial++) {
            std::vector<CowAggregateEntry> e;
            for (size_t i = 0; i < n; i++) {
                uint64_t w = rnd() % 100;
                if (trial == 1) w = (rnd() % 4 == 0) ? rnd() % 100000 : 0;
                if (trial == 2) w = rnd() % 2;          // target==0 territory
                if (trial == 3) w = (i + 1 == n) ? 1000000 : 0; // weight at end
                e.push_back({w, (rnd() & 1) != 0});
            }
            checkAll<64, 64>(e);
            if (n <= 129) checkAll<4, 3>(e);
            if (n <= 65) checkAll<2, 2>(e);
        }
    }
    // build via accessor, called in order
    size_t expect = 0;
    auto t = CowAggregateTree<>::build(1000, [&](size_t i) {
        assert(i == expect++);
        return CowAggregateEntry{i, i % 2 == 0};
    });
    assert(t.aggregate().weight == 999ull * 1000 / 2);
    assert(t.aggregate().live == 500);
    printf("cow unit PASS depth(35000)=%zu nodes=%zu\n",
           CowAggregateTree<>::build(std::vector<CowAggregateEntry>(35000, {10, true})).depth(),
           CowAggregateTree<>::build(std::vector<CowAggregateEntry>(35000, {10, true})).nodeCount());
    return 0;
}
EOF
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -Isrc \
    "$WORK/cow_unit.cpp" -o "$WORK/cow_unit" \
    || fail "CoW unit test does not compile"
"$WORK/cow_unit" || fail "CoW unit test failed"
pass "structural: snapshot isolation, path-copy sharing, aggregates, partition == old scan"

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

# Fixture: same shape as check-t-apk-incr-bootstrap, so the
# hot build materialises a strict subset of the bootstrap
# segment through the CoW-partitioned ranges.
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
build_fixture() { # build_fixture <bin> <cache-dir> <out.apk> <log>
    "$1" build-t-apk --carrier activity --cache-dir "$2" \
        --package com.example.bootstrap_probe --label probe \
        --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$3" > "$4" 2>&1 \
        || { cat "$4"; fail "fixture build $3"; }
}
build_fixture "$ASTER" "$WORK/cache" "$WORK/cold.apk" "$WORK/cold.out"
build_fixture "$ASTER" "$WORK/cache" "$WORK/hot.apk" "$WORK/hot.out"
grep -q "cache bootstrap hit (segmented" "$WORK/hot.out" \
    || { cat "$WORK/hot.out"; fail "hot build did not hit segmented bootstrap"; }
[ "$(sha "$WORK/cold.apk")" = "$(sha "$WORK/hot.apk")" ] \
    || fail "hot APK differs from cold APK"
"$ASTER" verify-t-apk "$WORK/hot.apk" > "$WORK/hot.verify" 2>&1 \
    || { cat "$WORK/hot.verify"; fail "hot APK verify"; }
echo "fixture apk sha256=$(sha "$WORK/hot.apk") size=$(wc -c < "$WORK/hot.apk")"
pass "fixture cold/hot byte-identical, segmented hit, verify PASS"

if [ -n "${ASTER_OLD:-}" ]; then
    build_fixture "$ASTER_OLD" "$WORK/cache-old" \
        "$WORK/old-cold.apk" "$WORK/old-cold.out"
    build_fixture "$ASTER_OLD" "$WORK/cache-old" \
        "$WORK/old-hot.apk" "$WORK/old-hot.out"
    [ "$(sha "$WORK/old-cold.apk")" = "$(sha "$WORK/cold.apk")" ] \
        || fail "ASTER_OLD cold APK differs from new cold APK"
    [ "$(sha "$WORK/old-hot.apk")" = "$(sha "$WORK/hot.apk")" ] \
        || fail "ASTER_OLD hot APK differs from new hot APK"
    pass "ASTER_OLD fixture byte-identical cold+hot"
else
    echo "SKIP: ASTER_OLD not set; old-binary byte comparison not run"
fi

# Full-library template build (79-file stdlib-t + template
# initial code), only when the template source is provided
# (it lives outside the repo).
if [ -n "${ASTER_TEMPLATE_T:-}" ]; then
    [ -f "$ASTER_TEMPLATE_T" ] || fail "ASTER_TEMPLATE_T not found"
    STDLIB79=$(find "$REPO/stdlib-t" -name '*.t' | sort)
    build_template() { # build_template <bin> <cache-dir> <out.apk> <log>
        # shellcheck disable=SC2086
        "$1" build-t-apk --carrier activity \
            --placeholder-externals \
            --runtime-dir "$REPO/src/runtime" --cache-dir "$2" \
            --package com.example.tieapp_new_default \
            --label tieapp_new_default --so-name tieapp \
            $STDLIB79 "$ASTER_TEMPLATE_T" -o "$3" > "$4" 2>&1 \
            || { cat "$4"; fail "template build $3"; }
    }
    build_template "$ASTER" "$WORK/tcache" \
        "$WORK/tpl-cold.apk" "$WORK/tpl-cold.out"
    build_template "$ASTER" "$WORK/tcache" \
        "$WORK/tpl-hot.apk" "$WORK/tpl-hot.out"
    grep -q "cache bootstrap hit (segmented" "$WORK/tpl-hot.out" \
        || { cat "$WORK/tpl-hot.out"; fail "template hot build did not hit segmented bootstrap"; }
    [ "$(sha "$WORK/tpl-cold.apk")" = "$(sha "$WORK/tpl-hot.apk")" ] \
        || fail "template hot APK differs from cold APK"
    "$ASTER" verify-t-apk "$WORK/tpl-hot.apk" \
        > "$WORK/tpl.verify" 2>&1 \
        || { cat "$WORK/tpl.verify"; fail "template APK verify"; }
    echo "template apk sha256=$(sha "$WORK/tpl-hot.apk") size=$(wc -c < "$WORK/tpl-hot.apk")"
    pass "template full-library cold/hot byte-identical, verify PASS"
    if [ -n "${ASTER_OLD:-}" ]; then
        build_template "$ASTER_OLD" "$WORK/tcache-old" \
            "$WORK/tpl-old-cold.apk" "$WORK/tpl-old-cold.out"
        build_template "$ASTER_OLD" "$WORK/tcache-old" \
            "$WORK/tpl-old-hot.apk" "$WORK/tpl-old-hot.out"
        [ "$(sha "$WORK/tpl-old-cold.apk")" = "$(sha "$WORK/tpl-cold.apk")" ] \
            || fail "ASTER_OLD template cold APK differs from new"
        [ "$(sha "$WORK/tpl-old-hot.apk")" = "$(sha "$WORK/tpl-hot.apk")" ] \
            || fail "ASTER_OLD template hot APK differs from new"
        pass "ASTER_OLD template full-library byte-identical cold+hot"
    fi
else
    echo "SKIP: ASTER_TEMPLATE_T not set; template full-library build not run"
fi
echo "ALL PASS check-t-apk-cow-snapshot"
