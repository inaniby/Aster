// Copy-on-write aggregate B-tree snapshot.
//
// Structural idea (reference only, no code taken): the
// Lib-CodeEditor text buffer keeps an immutable, fanout
// tree whose nodes cache subtree aggregates, so a snapshot
// is just a root pointer and an edit copies only the
// root-to-leaf path. This header applies the same shape to
// Aster's AST/materialise side: a sequence of weighted
// slots (span byte lengths, live/dead) indexed by a
// balanced fanout tree with per-node aggregates.
//
// Properties:
//  - Nodes are immutable and shared via
//    std::shared_ptr<const Node>; a snapshot is O(1)
//    (copy the root pointer) and stays valid and unchanged
//    no matter what updates are derived from it later.
//  - A point update copies only the root-to-leaf path
//    (O(depth * fanout) work); every other node is shared
//    with the previous version.
//  - Each node caches its subtree aggregate: entry count,
//    total weight (byte_len) and live count, so totals are
//    O(1) at the root and order statistics by weight
//    ("first prefix reaching k bytes", partition points)
//    descend one path: O(depth * fanout), i.e. O(log N)
//    for bounded fanout.
//  - Bulk build is bottom-up O(N): entries are grouped
//    into leaves, leaves into internal nodes, with group
//    sizes balanced to within one, so the tree is balanced
//    by construction and no rebalancing is ever needed
//    (the sequence length is fixed; updates replace an
//    entry in place, they do not insert or erase).
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_set>
#include <utility>
#include <vector>

namespace aster {

// One slot in the sequence: its weight (span byte length
// for materialise work partitioning) and whether it is
// live (dead slots may still carry weight, e.g. a layout
// placeholder global).
struct CowAggregateEntry {
    uint64_t weight = 0;
    bool live = false;
};

// Subtree aggregate cached in every node.
struct CowAggregate {
    uint64_t count = 0;   // entries in the subtree
    uint64_t weight = 0;  // sum of entry weights
    uint64_t live = 0;    // entries with live == true
};

template <size_t LeafFanout = 64, size_t InternalFanout = 64>
class CowAggregateTree {
    static_assert(LeafFanout >= 2, "leaf fanout too small");
    static_assert(InternalFanout >= 2,
                  "internal fanout too small");

    struct Node {
        bool leaf = true;
        CowAggregate agg;
        // Leaf nodes only.
        std::vector<CowAggregateEntry> entries;
        // Internal nodes only.
        std::vector<std::shared_ptr<const Node>> children;
    };
    using NodePtr = std::shared_ptr<const Node>;

    NodePtr root_;

    explicit CowAggregateTree(NodePtr root)
        : root_(std::move(root)) {}

    static CowAggregate aggregateOf(
            const std::vector<CowAggregateEntry>& entries) {
        CowAggregate agg;
        agg.count = entries.size();
        for (const auto& e : entries) {
            agg.weight += e.weight;
            if (e.live) agg.live++;
        }
        return agg;
    }
    static CowAggregate aggregateOf(
            const std::vector<NodePtr>& children) {
        CowAggregate agg;
        for (const auto& c : children) {
            agg.count += c->agg.count;
            agg.weight += c->agg.weight;
            agg.live += c->agg.live;
        }
        return agg;
    }
    static NodePtr makeLeaf(
            std::vector<CowAggregateEntry> entries) {
        auto node = std::make_shared<Node>();
        node->leaf = true;
        node->agg = aggregateOf(entries);
        node->entries = std::move(entries);
        return node;
    }
    static NodePtr makeInternal(std::vector<NodePtr> children) {
        auto node = std::make_shared<Node>();
        node->leaf = false;
        node->agg = aggregateOf(children);
        node->children = std::move(children);
        return node;
    }

    // Split `total` items into ceil(total/fanout) groups
    // whose sizes differ by at most one; returns the group
    // sizes in order. Balanced groups keep every level of
    // the bulk-built tree within one entry of full.
    static std::vector<size_t> groupSizes(size_t total,
                                          size_t fanout) {
        std::vector<size_t> sizes;
        if (total == 0) return sizes;
        size_t groups = (total + fanout - 1) / fanout;
        size_t base = total / groups;
        size_t extra = total % groups;
        sizes.reserve(groups);
        for (size_t g = 0; g < groups; g++)
            sizes.push_back(base + (g < extra ? 1 : 0));
        return sizes;
    }

    static NodePtr updateRec(const NodePtr& node, size_t index,
                             CowAggregateEntry entry) {
        if (node->leaf) {
            std::vector<CowAggregateEntry> entries =
                node->entries;
            entries[index] = entry;
            return makeLeaf(std::move(entries));
        }
        std::vector<NodePtr> children = node->children;
        size_t at = index;
        for (size_t c = 0; c < children.size(); c++) {
            size_t childCount =
                static_cast<size_t>(children[c]->agg.count);
            if (at < childCount) {
                children[c] =
                    updateRec(children[c], at, entry);
                break;
            }
            at -= childCount;
        }
        return makeInternal(std::move(children));
    }

    static void collectNodes(const NodePtr& node,
                             std::unordered_set<const Node*>& out) {
        if (!node || !out.insert(node.get()).second) return;
        for (const auto& c : node->children)
            collectNodes(c, out);
    }
    static size_t countShared(
            const NodePtr& node,
            const std::unordered_set<const Node*>& other) {
        if (!node) return 0;
        size_t n = other.count(node.get()) ? 1 : 0;
        for (const auto& c : node->children)
            n += countShared(c, other);
        return n;
    }

  public:
    CowAggregateTree() = default;

    // Bulk-build from `count` entries; entryAt(i) is called
    // exactly once per index, in increasing order.
    template <typename EntryAt>
    static CowAggregateTree build(size_t count,
                                  EntryAt&& entryAt) {
        if (count == 0) return CowAggregateTree();
        std::vector<NodePtr> level;
        size_t at = 0;
        for (size_t size : groupSizes(count, LeafFanout)) {
            std::vector<CowAggregateEntry> entries;
            entries.reserve(size);
            for (size_t i = 0; i < size; i++)
                entries.push_back(entryAt(at++));
            level.push_back(makeLeaf(std::move(entries)));
        }
        while (level.size() > 1) {
            std::vector<NodePtr> next;
            size_t childAt = 0;
            for (size_t size :
                 groupSizes(level.size(), InternalFanout)) {
                std::vector<NodePtr> children;
                children.reserve(size);
                for (size_t i = 0; i < size; i++)
                    children.push_back(
                        std::move(level[childAt++]));
                next.push_back(
                    makeInternal(std::move(children)));
            }
            level = std::move(next);
        }
        return CowAggregateTree(std::move(level[0]));
    }
    static CowAggregateTree build(
            const std::vector<CowAggregateEntry>& entries) {
        return build(entries.size(), [&](size_t i) {
            return entries[i];
        });
    }

    // O(1) snapshot: shares every node with this tree and
    // is isolated from any update derived afterwards.
    CowAggregateTree snapshot() const { return *this; }

    bool empty() const { return !root_; }
    size_t size() const {
        return root_ ? static_cast<size_t>(root_->agg.count)
                     : 0;
    }
    CowAggregate aggregate() const {
        return root_ ? root_->agg : CowAggregate();
    }
    size_t depth() const {
        size_t d = 0;
        NodePtr node = root_;
        while (node) {
            d++;
            node = node->leaf ? NodePtr()
                              : node->children[0];
        }
        return d;
    }

    // Entry at `index` (precondition: index < size()).
    CowAggregateEntry at(size_t index) const {
        NodePtr node = root_;
        while (node && !node->leaf) {
            for (const auto& c : node->children) {
                size_t childCount =
                    static_cast<size_t>(c->agg.count);
                if (index < childCount) {
                    node = c;
                    break;
                }
                index -= childCount;
            }
        }
        return node ? node->entries[index]
                    : CowAggregateEntry();
    }

    // Point update: returns a new tree sharing every node
    // with this one except the copied root-to-leaf path.
    // This tree (and any snapshot of it) is unchanged.
    // Out-of-range index returns a snapshot unchanged.
    CowAggregateTree updated(size_t index,
                             CowAggregateEntry entry) const {
        if (!root_ || index >= size()) return *this;
        return CowAggregateTree(
            updateRec(root_, index, entry));
    }

    // Sum of weights of the first k entries (k clamped to
    // size()). One root-to-leaf descent.
    uint64_t prefixWeight(size_t k) const {
        if (k > size()) k = size();
        uint64_t sum = 0;
        NodePtr node = root_;
        while (node && !node->leaf) {
            bool descended = false;
            for (const auto& c : node->children) {
                size_t childCount =
                    static_cast<size_t>(c->agg.count);
                if (k >= childCount) {
                    sum += c->agg.weight;
                    k -= childCount;
                    if (k == 0) return sum;
                } else {
                    node = c;
                    descended = true;
                    break;
                }
            }
            if (!descended) return sum;
        }
        if (node)
            for (size_t i = 0; i < k; i++)
                sum += node->entries[i].weight;
        return sum;
    }

    // Number of live entries among the first k (k clamped
    // to size()). One root-to-leaf descent, like
    // prefixWeight; the materialise plan uses it as the
    // output-index rank of the first live function in a
    // worker range.
    uint64_t prefixLive(size_t k) const {
        if (k > size()) k = size();
        uint64_t sum = 0;
        NodePtr node = root_;
        while (node && !node->leaf) {
            bool descended = false;
            for (const auto& c : node->children) {
                size_t childCount =
                    static_cast<size_t>(c->agg.count);
                if (k >= childCount) {
                    sum += c->agg.live;
                    k -= childCount;
                    if (k == 0) return sum;
                } else {
                    node = c;
                    descended = true;
                    break;
                }
            }
            if (!descended) return sum;
        }
        if (node)
            for (size_t i = 0; i < k; i++)
                if (node->entries[i].live) sum++;
        return sum;
    }

    // Smallest k in [0, size()] whose prefix weight reaches
    // `threshold` (prefixWeight(k) >= threshold), or
    // size_t(-1) when the total weight is below threshold.
    // threshold == 0 yields k == 0. Zero-weight entries
    // never trigger the crossing: the returned k is the
    // first prefix that reaches the threshold, so the
    // entry just before k (if any) has positive weight
    // whenever threshold > 0.
    size_t firstPrefixAtLeast(uint64_t threshold) const {
        if (threshold == 0) return 0;
        if (!root_ || root_->agg.weight < threshold)
            return static_cast<size_t>(-1);
        uint64_t acc = 0;      // weight before this subtree
        size_t indexBefore = 0;  // entries before it
        NodePtr node = root_;
        // Invariant: acc < threshold <= acc + node weight.
        while (!node->leaf) {
            for (const auto& c : node->children) {
                if (acc + c->agg.weight >= threshold) {
                    node = c;
                    break;
                }
                acc += c->agg.weight;
                indexBefore +=
                    static_cast<size_t>(c->agg.count);
            }
        }
        for (size_t i = 0; i < node->entries.size(); i++) {
            acc += node->entries[i].weight;
            if (acc >= threshold) return indexBefore + i + 1;
        }
        return static_cast<size_t>(-1);  // unreachable
    }

    // Partition [0, size()) into at most `ranges` contiguous
    // ranges by weight, reproducing the historical linear
    // scan in bootstrapSnapshotMaterialise exactly:
    //
    //   target = totalWeight / ranges   (integer division)
    //   acc = 0; begin = 0
    //   for i in [0, size):
    //       acc += weight[i]
    //       if acc >= target and ranges emitted + 1 < ranges:
    //           emit [begin, i+1); begin = i+1; acc = 0
    //   emit [begin, size)
    //
    // Equivalence: a cut after position k (begin < k) is
    // emitted by the scan at the first k with
    // prefixWeight(k) - prefixWeight(begin) >= target,
    // i.e. the first k with prefixWeight(k) >=
    // prefixWeight(begin) + target -- exactly
    // firstPrefixAtLeast of that threshold, except when
    // target == 0: then the scan cuts after the very next
    // entry (acc = weight[begin] >= 0 always), while
    // firstPrefixAtLeast(prefixWeight(begin)) may return
    // some k <= begin (the prefix already reached that
    // weight earlier, possibly across zero-weight entries);
    // clamping k up to begin + 1 restores the scan's cut.
    // When target > 0 no clamp can trigger:
    // prefixWeight(begin) < prefixWeight(begin) + target,
    // so the first reaching prefix is past begin. When the
    // remaining weight never reaches target,
    // firstPrefixAtLeast returns -1 and the scan likewise
    // emits no further cut, leaving one final range (which
    // may be empty when a cut landed exactly at size()).
    // Each cut is one descent: O(ranges * log N) instead of
    // the scan's O(N), and the snapshot can be reused for
    // any ranges value without rescanning the slots.
    std::vector<std::pair<size_t, size_t>> partitionByWeight(
            size_t ranges) const {
        std::vector<std::pair<size_t, size_t>> out;
        size_t n = size();
        if (ranges == 0) {
            out.push_back({0, n});
            return out;
        }
        uint64_t target = aggregate().weight / ranges;
        size_t begin = 0;
        while (out.size() + 1 < ranges && begin < n) {
            uint64_t threshold = prefixWeight(begin) + target;
            size_t k = firstPrefixAtLeast(threshold);
            if (k == static_cast<size_t>(-1)) break;
            if (k <= begin) k = begin + 1;  // target == 0
            out.push_back({begin, k});
            begin = k;
        }
        out.push_back({begin, n});
        return out;
    }

    // Introspection for tests/diagnostics: total node count
    // and how many nodes this tree shares with `other`
    // (snapshot: all of them; one point update: all but the
    // copied root-to-leaf path).
    size_t nodeCount() const {
        std::unordered_set<const Node*> nodes;
        collectNodes(root_, nodes);
        return nodes.size();
    }
    size_t sharedNodeCount(const CowAggregateTree& other) const {
        std::unordered_set<const Node*> theirs;
        collectNodes(other.root_, theirs);
        return countShared(root_, theirs);
    }
};

} // namespace aster
