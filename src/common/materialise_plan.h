// Cross-round reusable materialise plan for the bootstrap
// snapshot (2026-12-17).
//
// The three structures from the previous round -- RLE live
// runs (rle_runs.h), the CoW aggregate B-tree
// (cow_aggregate_tree.h) and the slot list -- were rebuilt
// from scratch on every build: RLE encoding is O(items) and
// the CoW bulk build is O(slots), so no round ever got
// faster. This header is the resident form: a plan holds
// the live-state array, its RLE encoding and a CoW tree
// indexed by *item* (not by emitted slot), so the sequence
// length is fixed for a given snapshot shape and every
// live-state flip -- dead/live/extern-stub function, live/
// placeholder global -- is one CoW point update (root-to-
// leaf path copy) plus one local RLE exception update.
// Dead functions carry weight 0 and live == false in the
// tree; the root aggregate's live count is exactly the
// number of materialised functions, and prefixLive(k) is
// the output index of the first live function at or after
// item k, which is what a worker range starting at k
// needs. Emitted slots (live functions + every global),
// their order, output indices and weights are the same as
// the old slot-list scan; only the work partitioning cuts
// may land on a zero-weight dead function, which emits
// nothing either way, so the materialised output -- and
// hence the package bytes -- are unchanged.
//
// Reuse is fail-closed. A resident plan is reused only
// when every identity check passes: same snapshot key
// (the content-addressed bootstrap cache key, which covers
// the compiler hash and the synthesised bootstrap source),
// same fn/gl counts, same snapshot shape fingerprint
// (per-item span/flags/header shape, computed once when
// the snapshot is parsed), same item count in live array,
// RLE runs and tree, and every live value in {0,1,2}. Any
// mismatch, a delta larger than the point-update budget,
// or an exception overlay grown past its cap falls back
// to a full rebuild and says so in the stats; a stale or
// foreign plan can cost time, never produce a wrong plan.
// The delta scan itself is one memcmp-fast pass over the
// live bytes (the closure that produced them already wrote
// every byte); everything the old path rebuilt -- RLE
// encoding, slot list, tree bulk build with its ~items/64
// node allocations -- is skipped on an exact hit and
// reduced to O(delta * depth) path copies on a point hit.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "cow_aggregate_tree.h"
#include "rle_runs.h"

namespace aster {

struct MaterialisePlan {
    bool valid = false;
    std::string key;        // bootstrap snapshot cache key
    uint32_t fnCount = 0;
    uint32_t glCount = 0;
    uint64_t shapeFp = 0;   // snapshot shape fingerprint
    std::vector<char> live; // 0 dead, 1 live, 2 extern stub
    RleRuns<char> liveRuns; // base 0/1 runs + exceptions
    CowAggregateTree<> tree;  // one entry per item
    size_t nodeCount = 0;     // tree nodes, cached at build
                              // (nodeCount() walks the tree
                              // with a hash set: never on
                              // the reuse hot path)
    size_t fnOut() const {
        return static_cast<size_t>(tree.aggregate().live);
    }
    uint64_t totalBytes() const {
        return tree.aggregate().weight;
    }
    // Emitted slots: live functions + every global.
    size_t slotCount() const { return fnOut() + glCount; }
    size_t deadFnSkipped() const { return fnCount - fnOut(); }
};

enum class MaterialisePlanMode {
    Full,     // no resident plan: built from scratch
    Exact,    // resident plan, live identical: reused as-is
    Point,    // resident plan + CoW/RLE point updates
    Fallback, // resident plan rejected: full rebuild
};

struct MaterialisePlanStats {
    MaterialisePlanMode mode = MaterialisePlanMode::Full;
    const char* reason = "no-resident-plan";
    size_t delta = 0;         // live entries that changed
    size_t pointUpdates = 0;  // CoW path-copy updates applied
    size_t sharedNodes = 0;   // tree nodes shared with
                              // resident (exact on Exact,
                              // lower bound on Point: at
                              // most delta*depth unshared)
    size_t nodeCount = 0;     // tree nodes in the plan used
    const char* modeName() const {
        switch (mode) {
            case MaterialisePlanMode::Full: return "full";
            case MaterialisePlanMode::Exact: return "exact";
            case MaterialisePlanMode::Point: return "point";
            case MaterialisePlanMode::Fallback:
                return "fallback";
        }
        return "?";
    }
};

// Point-update budget: a delta past this is cheaper to
// rebuild than to path-copy entry by entry (each update
// copies depth nodes). Also bounds the RLE exception
// overlay a resident plan may accumulate before a fresh
// encoding compacts it.
inline size_t materialisePlanMaxDelta(size_t items) {
    size_t budget = items / 8;
    return budget < 256 ? 256 : budget;
}
inline size_t materialisePlanMaxExceptions(size_t items) {
    size_t cap = items / 4;
    return cap < 1024 ? 1024 : cap;
}

// Fresh RLE encoding of a live array: base runs over
// (live == 2 ? 0 : live), extern stubs as exceptions.
inline RleRuns<char> encodeLiveRuns(
        const std::vector<char>& live) {
    RleRuns<char> runs;
    size_t i = 0;
    while (i < live.size()) {
        char base = live[i] == 2 ? 0 : live[i];
        size_t begin = i;
        while (i < live.size() &&
               (live[i] == 2 ? 0 : live[i]) == base)
            i++;
        runs.appendRun(base, i - begin);
    }
    for (size_t j = 0; j < live.size(); j++)
        if (live[j] == 2) runs.setException(j, 2);
    return runs;
}

// Build a plan from scratch. entryAt(i, liveValue) returns
// the tree entry for item i under that live value; it is
// called once per item, in order.
template <typename EntryAt>
MaterialisePlan buildMaterialisePlan(
        const std::string& key, uint32_t fnCount,
        uint32_t glCount, uint64_t shapeFp,
        const std::vector<char>& live, EntryAt&& entryAt) {
    MaterialisePlan plan;
    plan.valid = true;
    plan.key = key;
    plan.fnCount = fnCount;
    plan.glCount = glCount;
    plan.shapeFp = shapeFp;
    plan.live = live;
    plan.liveRuns = encodeLiveRuns(live);
    plan.tree = CowAggregateTree<>::build(
        live.size(), [&](size_t i) {
            return entryAt(i, live[i]);
        });
    plan.nodeCount = plan.tree.nodeCount();
    return plan;
}

// Try to reuse `resident` for the new live array. On Exact
// the caller keeps using `resident` itself (out is left
// untouched); on Point, out is the updated plan sharing
// every tree node with resident except the copied
// root-to-leaf paths; on Fallback out is a full rebuild
// and stats.reason names the failed check. entryAt is
// only called for changed entries (Point) or every entry
// (Fallback).
template <typename EntryAt>
MaterialisePlanStats updateMaterialisePlan(
        const MaterialisePlan& resident,
        const std::string& key, uint32_t fnCount,
        uint32_t glCount, uint64_t shapeFp,
        const std::vector<char>& live, EntryAt&& entryAt,
        MaterialisePlan& out) {
    MaterialisePlanStats stats;
    auto fallback = [&](const char* reason) {
        stats.mode = MaterialisePlanMode::Fallback;
        stats.reason = reason;
        out = buildMaterialisePlan(key, fnCount, glCount,
                                   shapeFp, live, entryAt);
        stats.nodeCount = out.nodeCount;
        return stats;
    };
    if (!resident.valid) return fallback("plan-invalid");
    if (resident.key != key) return fallback("key-mismatch");
    if (resident.fnCount != fnCount ||
        resident.glCount != glCount)
        return fallback("shape-count-mismatch");
    if (resident.shapeFp != shapeFp)
        return fallback("shape-fingerprint-mismatch");
    if (live.size() != resident.live.size() ||
        live.size() !=
            static_cast<size_t>(fnCount) + glCount ||
        resident.liveRuns.size() != live.size() ||
        resident.tree.size() != live.size())
        return fallback("item-count-mismatch");
    // Exact first: one memcmp, no per-entry work at all.
    // The resident live values were validated when the
    // plan was built/updated, so identical bytes are
    // already known in-range.
    if (live.empty() ||
        std::memcmp(live.data(), resident.live.data(),
                    live.size()) == 0) {
        stats.mode = MaterialisePlanMode::Exact;
        stats.reason = "live-identical";
        stats.nodeCount = resident.nodeCount;
        stats.sharedNodes = stats.nodeCount;
        return stats;
    }
    std::vector<size_t> changed;
    for (size_t i = 0; i < live.size(); i++) {
        if (live[i] < 0 || live[i] > 2)
            return fallback("live-value-out-of-range");
        if (live[i] != resident.live[i]) changed.push_back(i);
    }
    stats.delta = changed.size();
    if (changed.size() > materialisePlanMaxDelta(live.size()))
        return fallback("delta-over-budget");
    // Local updates only: copy the plan shell (live bytes,
    // RLE runs/exceptions; the tree root is shared), then
    // one RLE exception update and one CoW path-copy point
    // update per changed entry.
    out = resident;
    for (size_t i : changed) {
        out.live[i] = live[i];
        out.liveRuns.setException(i, live[i]);
        out.tree = out.tree.updated(i, entryAt(i, live[i]));
        stats.pointUpdates++;
    }
    if (out.liveRuns.exceptionCount() >
        materialisePlanMaxExceptions(live.size())) {
        // Compaction: the overlay outgrew a fresh encoding.
        // The tree point updates above are still exact, so
        // only the RLE encoding is rebuilt -- but report it
        // as a fallback so the counters never claim a pure
        // point update that also re-encoded.
        MaterialisePlanStats fb =
            fallback("rle-exception-cap");
        fb.delta = stats.delta;
        return fb;
    }
    stats.mode = MaterialisePlanMode::Point;
    stats.reason = "delta-within-budget";
    stats.nodeCount = out.nodeCount;
    size_t copied = stats.pointUpdates * out.tree.depth();
    stats.sharedNodes = stats.nodeCount > copied
                            ? stats.nodeCount - copied
                            : 0;
    return stats;
}

} // namespace aster
