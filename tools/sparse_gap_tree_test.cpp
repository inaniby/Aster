// Structural unit test for src/common/sparse_gap_tree.h
// (relative-gap sparse tree). Run by
// tools/check-t-apk-sparse-gap.sh. Old-fail: this file does
// not compile against a pre-sparse-gap tree (the header does
// not exist there).
#include "common/sparse_gap_tree.h"

#include <cassert>
#include <cstdio>
#include <map>
#include <random>
#include <utility>
#include <vector>

using aster::SparseGapTree;

static void checkGaps(const SparseGapTree<int>& tree,
                      std::vector<uint64_t> want) {
    assert(tree.gaps() == want);
    assert(tree.validate());
}

int main() {
    // Gap encoding: entries 10/20/35 store gaps 11/10/15
    // (first gap is index+1, the rest are distances).
    SparseGapTree<int> tree;
    assert(tree.empty() && tree.size() == 0);
    assert(tree.find(10) == nullptr);
    assert(tree.insert(10, 1));
    assert(tree.insert(20, 2));
    assert(tree.insert(35, 3));
    assert(!tree.insert(20, 99));  // duplicate: no change
    assert(*tree.find(20) == 2);
    assert(tree.getOr(21, -1) == -1);
    checkGaps(tree, {11, 10, 15});
    assert(tree.span() == 36);

    // shiftAfter rewrites exactly one stored gap: the first
    // moved entry's. Later gaps are relative to moved
    // predecessors and stay put.
    assert(tree.shiftAfter(20, 5));  // 10/20/40
    checkGaps(tree, {11, 10, 20});
    assert(*tree.find(40) == 3 && !tree.find(35));
    assert(tree.shiftAfter(10, -3));  // 10/17/37
    checkGaps(tree, {11, 7, 20});
    assert(*tree.find(17) == 2 && *tree.find(37) == 3);
    // Colliding shift is rejected without change.
    assert(!tree.shiftAfter(10, -7));
    checkGaps(tree, {11, 7, 20});
    // Shifting everything (pos = -1) rewrites the first gap.
    assert(tree.shiftAfter(-1, 100));  // 110/117/137
    checkGaps(tree, {111, 7, 20});
    assert(tree.shiftAfter(100000, 5));  // nothing after pos
    checkGaps(tree, {111, 7, 20});

    // Erase: the following gap absorbs the removed one, no
    // other absolute index moves.
    assert(tree.erase(117));
    assert(!tree.erase(117));
    assert(*tree.find(137) == 3);
    checkGaps(tree, {111, 27});

    // Iteration recovers absolute indices in order.
    {
        std::vector<std::pair<uint64_t, int>> seen;
        for (auto entry : tree)
            seen.push_back({entry.first, entry.second});
        assert(seen.size() == 2);
        assert(seen[0] == std::make_pair(uint64_t(110), 1));
        assert(seen[1] == std::make_pair(uint64_t(137), 3));
    }

    // Randomised differential test against std::map oracle:
    // insert / assign / erase / find / shiftAfter.
    {
        SparseGapTree<int> sparse;
        std::map<uint64_t, int> oracle;
        std::mt19937_64 rng(42);
        for (int step = 0; step < 20000; step++) {
            int op = static_cast<int>(rng() % 5);
            uint64_t index = rng() % 500;
            if (op == 0) {
                bool got = sparse.insert(index, step);
                bool want =
                    oracle.emplace(index, step).second;
                assert(got == want);
            } else if (op == 1) {
                sparse.insertOrAssign(index, step);
                oracle[index] = step;
            } else if (op == 2) {
                assert(sparse.erase(index) ==
                       (oracle.erase(index) > 0));
            } else if (op == 3) {
                const int* value = sparse.find(index);
                auto it = oracle.find(index);
                assert((value == nullptr) ==
                       (it == oracle.end()));
                if (value) assert(*value == it->second);
            } else {
                int64_t pos =
                    static_cast<int64_t>(rng() % 500) - 1;
                int64_t delta =
                    static_cast<int64_t>(rng() % 41) - 20;
                bool ok = true;
                for (const auto& kv : oracle)
                    if (static_cast<int64_t>(kv.first) >
                            pos &&
                        static_cast<int64_t>(kv.first) +
                                delta <=
                            pos)
                        ok = false;
                assert(sparse.shiftAfter(pos, delta) == ok);
                if (ok) {
                    std::map<uint64_t, int> moved;
                    for (const auto& kv : oracle) {
                        uint64_t key = kv.first;
                        if (static_cast<int64_t>(key) > pos)
                            key = static_cast<uint64_t>(
                                static_cast<int64_t>(key) +
                                delta);
                        moved[key] = kv.second;
                    }
                    oracle = moved;
                }
            }
            if (step % 997 == 0) {
                assert(sparse.validate());
                assert(sparse.size() == oracle.size());
                auto it = oracle.begin();
                for (auto entry : sparse) {
                    assert(it != oracle.end());
                    assert(entry.first == it->first);
                    assert(entry.second == it->second);
                    ++it;
                }
                assert(it == oracle.end());
                uint64_t sum = 0;
                for (uint64_t gap : sparse.gaps()) {
                    assert(gap >= 1);
                    sum += gap;
                }
                assert(sum == sparse.span());
                if (!oracle.empty())
                    assert(sparse.span() ==
                           oracle.rbegin()->first + 1);
            }
        }
        assert(sparse.validate());
    }

    // Bulk sorted build + merge-assign (the bootstrap
    // closure overlay path) at segment scale.
    {
        SparseGapTree<char> live;
        std::vector<std::pair<uint64_t, char>> entries;
        for (uint64_t i = 0; i < 35000; i += 7)
            entries.push_back({i, 1});
        live.assignSorted(entries);
        assert(live.size() == entries.size());
        assert(live.validate());
        assert(live.getOr(14, 0) == 1);
        assert(live.getOr(15, 0) == 0);
        live.mergeAssignSorted(
            {{14, 2}, {15, 2}, {100000, 1}});
        assert(live.getOr(14, 0) == 2);   // overwritten
        assert(live.getOr(15, 0) == 2);   // inserted
        assert(live.getOr(100000, 0) == 1);
        assert(live.size() == entries.size() + 2);
        assert(live.validate());
        // Move keeps the pool and contents.
        SparseGapTree<char> moved = std::move(live);
        assert(live.empty());
        assert(moved.size() == entries.size() + 2);
        assert(moved.validate());
        moved.insert(200000, 9);
        assert(moved.getOr(200000, 0) == 9);
        // Copy + equality (fixpoint grown-set copy/compare).
        SparseGapTree<char> copy = moved;
        assert(copy == moved && !(copy != moved));
        copy.insert(300000, 1);
        assert(copy != moved);
        SparseGapTree<char> assigned;
        assigned = moved;
        assert(assigned == moved);
        moved.clear();
        assert(moved.empty() && moved.validate());
        moved.insert(3, 1);  // pool reuse after clear
        assert(moved.getOr(3, 0) == 1 && moved.validate());
    }

    std::printf("PASS sparse_gap_tree unit\n");
    return 0;
}
