// Sparse gap tree: an ordered map from absolute indices to
// values that stores only the entries present, each encoded
// by its relative gap to the previous entry.
//
// Motivation (joint peer reachability): the kept-peer set
// of the joint DEX/native fixpoint holds a sparse subset of
// the peer universe (15 of 307 peers on the template build),
// yet the fixpoint copies, grows, compares and iterates it
// every iteration. A dense per-peer array pays for every
// dead peer; std::set pays a heap node per kept peer. This
// tree holds M entries for M kept peers in a chunked pool,
// iterates them in index order (recovering absolute indices
// from the gaps), and shifts a whole suffix by rewriting a
// single gap. (The bootstrap materialisation live set was
// measured first and rejected: 26648/35568 entries on the
// template build is dense, not sparse.)
//
// Encoding: entries in index order e0 < e1 < ... < e(M-1)
// store gap_i = e_i - e_(i-1), with e_(-1) defined as -1, so
// gap_0 = e_0 + 1 and every gap is >= 1. The absolute index
// of an entry is (sum of gaps up to it) - 1.
//
// Structure: a treap (randomised balanced BST) over the entry
// sequence. Each node caches its subtree gap sum and entry
// count, so locating an absolute index, inserting, erasing
// and shiftAfter are all expected O(log M). Priorities come
// from a fixed-seed splitmix64 stream: the shape is
// deterministic for a given operation sequence and never
// affects iteration order or results.
//
// shiftAfter(pos, delta) moves every entry with index > pos
// by delta. In gap encoding only the first moved entry's gap
// changes (by delta); every later gap is relative to its
// predecessor, which moved by the same amount. The split /
// merge below therefore touches O(log M) nodes and rewrites
// exactly one stored gap.
//
// Nodes come from a chunked pool owned by the tree (no
// per-entry allocation); erased nodes go on a free list.
// Iterators and find()
// pointers are invalidated by any mutating operation.
// Indices must stay below 2^63 (gap arithmetic is signed
// at the shift boundary); snapshot item indices are far
// below that.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace aster {

template <typename T>
class SparseGapTree {
    struct Node {
        uint64_t gap = 1;     // distance from previous entry
        uint64_t subGap = 1;  // sum of gaps in this subtree
        uint32_t subSize = 1; // entries in this subtree
        uint64_t prio = 0;
        Node* left = nullptr;
        Node* right = nullptr;
        T value{};
    };

public:
    SparseGapTree() = default;
    // Copying rebuilds from the source's iteration order in
    // one sorted pass (pool-chunk allocation, no per-entry
    // heap node), which is the fixpoint's per-iteration
    // grown-set copy.
    SparseGapTree(const SparseGapTree& other) {
        assignSorted(other.entries());
    }
    SparseGapTree& operator=(const SparseGapTree& other) {
        if (this != &other) assignSorted(other.entries());
        return *this;
    }
    bool operator==(const SparseGapTree& other) const {
        if (size() != other.size()) return false;
        auto mine = begin();
        auto theirs = other.begin();
        for (; mine != end(); ++mine, ++theirs)
            if (mine->first != theirs->first ||
                !(mine->second == theirs->second))
                return false;
        return true;
    }
    bool operator!=(const SparseGapTree& other) const {
        return !(*this == other);
    }
    SparseGapTree(SparseGapTree&& other) noexcept
        : root_(other.root_),
          chunks_(std::move(other.chunks_)),
          chunkAt_(other.chunkAt_),
          chunkUsed_(other.chunkUsed_),
          freeList_(other.freeList_),
          rngState_(other.rngState_) {
        other.root_ = nullptr;
        other.chunkUsed_ = 0;
        other.freeList_ = nullptr;
    }
    SparseGapTree& operator=(SparseGapTree&& other) noexcept {
        if (this != &other) {
            root_ = other.root_;
            chunks_ = std::move(other.chunks_);
            chunkAt_ = other.chunkAt_;
            chunkUsed_ = other.chunkUsed_;
            freeList_ = other.freeList_;
            rngState_ = other.rngState_;
            other.root_ = nullptr;
            other.chunkUsed_ = 0;
            other.freeList_ = nullptr;
        }
        return *this;
    }

    bool empty() const { return root_ == nullptr; }
    size_t size() const {
        return root_ ? root_->subSize : 0;
    }
    // One past the largest index, or 0 when empty. This is
    // the subtree gap sum of the root by construction.
    uint64_t span() const {
        return root_ ? root_->subGap : 0;
    }

    void clear() {
        root_ = nullptr;
        freeList_ = nullptr;
        chunkUsed_ = 0;
        // Chunks are kept for reuse; bump allocation simply
        // restarts in the first chunk.
        chunkAt_ = 0;
    }

    // Value at `index`, or nullptr when no entry is stored
    // there. Expected O(log M).
    const T* find(uint64_t index) const {
        const Node* node = root_;
        uint64_t basePlus1 = 0;  // predecessor index + 1
        while (node) {
            uint64_t leftGap =
                node->left ? node->left->subGap : 0;
            uint64_t nodeIndex =
                basePlus1 + leftGap + node->gap - 1;
            if (index == nodeIndex) return &node->value;
            if (index < nodeIndex) {
                node = node->left;
            } else {
                basePlus1 = nodeIndex + 1;
                node = node->right;
            }
        }
        return nullptr;
    }
    T* find(uint64_t index) {
        return const_cast<T*>(
            static_cast<const SparseGapTree*>(this)
                ->find(index));
    }
    bool contains(uint64_t index) const {
        return find(index) != nullptr;
    }
    T getOr(uint64_t index, T fallback) const {
        const T* v = find(index);
        return v ? *v : fallback;
    }

    // Insert a new entry; returns false (changing nothing)
    // when an entry already exists at `index`.
    bool insert(uint64_t index, T value) {
        Node *lo, *hi;
        split(root_, index, lo, hi);
        if (hi && firstIndex(hi) == index) {
            root_ = merge(lo, hi);
            return false;
        }
        Node* node = allocNode();
        node->gap = index + 1;  // canonical standalone form
        node->subGap = node->gap;
        node->subSize = 1;
        node->prio = nextPrio();
        node->left = node->right = nullptr;
        node->value = std::move(value);
        root_ = merge(merge(lo, node), hi);
        return true;
    }

    // Insert or overwrite the entry at `index`.
    void insertOrAssign(uint64_t index, T value) {
        if (T* existing = find(index)) {
            *existing = std::move(value);
            return;
        }
        insert(index, std::move(value));
    }

    // Remove the entry at `index`; false when absent. The
    // following entry's gap absorbs the removed gap, so no
    // other absolute index moves.
    bool erase(uint64_t index) {
        Node *lo, *rest;
        split(root_, index, lo, rest);
        Node *mid, *hi;
        split(rest, index + 1, mid, hi);
        bool erased = mid != nullptr;
        if (mid) releaseTree(mid);
        root_ = merge(lo, hi);
        return erased;
    }

    // Move every entry with index > pos by delta (delta may
    // be negative). Only the first moved entry's stored gap
    // changes. Returns false, changing nothing, when the
    // shift would move that entry to <= pos (colliding with
    // the unmoved prefix) or below index 0.
    bool shiftAfter(int64_t pos, int64_t delta) {
        if (delta == 0 || !root_) return true;
        uint64_t key =
            pos < 0 ? 0 : static_cast<uint64_t>(pos) + 1;
        Node *lo, *hi;
        split(root_, key, lo, hi);
        if (!hi) {
            root_ = lo;
            return true;
        }
        int64_t first =
            static_cast<int64_t>(firstIndex(hi));
        if (first + delta <= pos || first + delta < 0) {
            root_ = merge(lo, hi);
            return false;
        }
        // hi is in canonical form (first gap = first + 1);
        // shifting the whole suffix is this one gap rewrite.
        addToFirstGap(hi, delta);
        root_ = merge(lo, hi);
        return true;
    }

    // Replace the contents with `entries`, which must be
    // sorted by strictly increasing index. O(M) cartesian
    // build; gaps are derived from consecutive indices.
    void assignSorted(
            const std::vector<std::pair<uint64_t, T>>&
                entries) {
        clear();
        if (entries.empty()) return;
        // Cartesian tree by priority over the entry
        // sequence, built with a monotone stack.
        std::vector<Node*> stack;
        stack.reserve(64);
        uint64_t prev = 0;
        bool first = true;
        for (const auto& entry : entries) {
            Node* node = allocNode();
            node->gap = first ? entry.first + 1
                              : entry.first - prev;
            node->subGap = node->gap;
            node->subSize = 1;
            node->prio = nextPrio();
            node->left = node->right = nullptr;
            node->value = entry.second;
            prev = entry.first;
            first = false;
            Node* lastPopped = nullptr;
            while (!stack.empty() &&
                   stack.back()->prio > node->prio) {
                lastPopped = stack.back();
                stack.pop_back();
            }
            node->left = lastPopped;
            if (!stack.empty())
                stack.back()->right = node;
            stack.push_back(node);
        }
        root_ = stack.front();
        refresh(root_);
    }

    // Merge sorted unique `entries` into the tree,
    // overwriting values at indices already present. The
    // merge walks both sequences once and rebuilds, so it
    // is O(M + K) rather than K inserts.
    void mergeAssignSorted(
            const std::vector<std::pair<uint64_t, T>>&
                entries) {
        if (entries.empty()) return;
        if (!root_) {
            assignSorted(entries);
            return;
        }
        std::vector<std::pair<uint64_t, T>> merged;
        merged.reserve(size() + entries.size());
        size_t at = 0;
        for (auto entry : *this) {
            while (at < entries.size() &&
                   entries[at].first < entry.first) {
                merged.push_back(entries[at]);
                at++;
            }
            if (at < entries.size() &&
                entries[at].first == entry.first) {
                merged.push_back(entries[at]);
                at++;
            } else {
                merged.push_back(
                    {entry.first, entry.second});
            }
        }
        while (at < entries.size()) {
            merged.push_back(entries[at]);
            at++;
        }
        assignSorted(merged);
    }

    // All entries as (index, value) pairs in index order.
    std::vector<std::pair<uint64_t, T>> entries() const {
        std::vector<std::pair<uint64_t, T>> out;
        out.reserve(size());
        for (auto entry : *this)
            out.push_back({entry.first, entry.second});
        return out;
    }

    // Stored gaps in entry order. Exposed for tests and
    // diagnostics: this is the actual encoding, so a test
    // can assert that shiftAfter rewrote exactly one gap.
    std::vector<uint64_t> gaps() const {
        std::vector<uint64_t> out;
        out.reserve(size());
        std::vector<const Node*> stack;
        const Node* node = root_;
        while (node || !stack.empty()) {
            while (node) {
                stack.push_back(node);
                node = node->left;
            }
            node = stack.back();
            stack.pop_back();
            out.push_back(node->gap);
            node = node->right;
        }
        return out;
    }

    // Structural self-check for tests: heap order, subtree
    // sums/counts, gap >= 1, strictly increasing indices.
    bool validate() const {
        uint64_t gapSum = 0;
        uint32_t count = 0;
        return validateNode(root_, nullptr, gapSum,
                            count) &&
               gapSum == span() && count == size();
    }

    // Forward iteration in index order. Dereferencing
    // yields pair<index, value&> with the absolute index
    // recovered by accumulating gaps along the walk.
    template <bool Const>
    class Iterator {
        using NodePtr =
            typename std::conditional<Const, const Node*,
                                      Node*>::type;
        using ValueRef =
            typename std::conditional<Const, const T&,
                                      T&>::type;

    public:
        Iterator() = default;
        explicit Iterator(NodePtr root) {
            pushLeft(root);
            advanceToTop();
        }
        std::pair<uint64_t, ValueRef> operator*() const {
            return {static_cast<uint64_t>(index_),
                    current_->value};
        }
        // Arrow access through a small proxy holding the
        // recovered index and a value reference.
        struct Arrow {
            uint64_t first;
            ValueRef second;
            const Arrow* operator->() const { return this; }
        };
        Arrow operator->() const {
            return {static_cast<uint64_t>(index_),
                    current_->value};
        }
        Iterator& operator++() {
            NodePtr done = current_;
            stack_.pop_back();
            pushLeft(done->right);
            advanceToTop();
            return *this;
        }
        bool operator==(const Iterator& other) const {
            return current_ == other.current_;
        }
        bool operator!=(const Iterator& other) const {
            return current_ != other.current_;
        }

    private:
        void pushLeft(NodePtr node) {
            while (node) {
                stack_.push_back(node);
                node = node->left;
            }
        }
        void advanceToTop() {
            if (stack_.empty()) {
                current_ = nullptr;
                return;
            }
            current_ = stack_.back();
            // Gaps are relative to the previous entry in
            // sequence order, which is the previously
            // yielded entry regardless of tree shape.
            index_ += static_cast<int64_t>(current_->gap);
        }
        std::vector<NodePtr> stack_;
        NodePtr current_ = nullptr;
        int64_t index_ = -1;
    };
    using iterator = Iterator<false>;
    using const_iterator = Iterator<true>;
    iterator begin() { return iterator(root_); }
    iterator end() { return iterator(); }
    const_iterator begin() const {
        return const_iterator(root_);
    }
    const_iterator end() const { return const_iterator(); }

private:
    static constexpr size_t kChunkNodes = 1024;

    Node* allocNode() {
        if (freeList_) {
            Node* node = freeList_;
            freeList_ = freeList_->left;
            return node;
        }
        if (chunks_.empty() || chunkUsed_ == kChunkNodes) {
            if (chunkAt_ + 1 < chunks_.size()) {
                chunkAt_++;
            } else {
                chunks_.push_back(
                    std::make_unique<Node[]>(kChunkNodes));
                chunkAt_ = chunks_.size() - 1;
            }
            chunkUsed_ = 0;
        }
        return &chunks_[chunkAt_][chunkUsed_++];
    }
    void releaseTree(Node* node) {
        if (!node) return;
        releaseTree(node->left);
        releaseTree(node->right);
        node->left = freeList_;
        node->right = nullptr;
        freeList_ = node;
    }
    uint64_t nextPrio() {
        // splitmix64: deterministic priority stream.
        uint64_t z = (rngState_ += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }
    static void upd(Node* node) {
        if (!node) return;
        node->subGap = node->gap +
            (node->left ? node->left->subGap : 0) +
            (node->right ? node->right->subGap : 0);
        node->subSize = 1 +
            (node->left ? node->left->subSize : 0) +
            (node->right ? node->right->subSize : 0);
    }
    static void refresh(Node* node) {
        if (!node) return;
        refresh(node->left);
        refresh(node->right);
        upd(node);
    }
    static uint64_t firstIndex(const Node* node) {
        // Leftmost entry: its gap is relative to index -1
        // in canonical form, and no entry precedes it.
        uint64_t gap = 0;
        while (node) {
            gap = node->gap;
            node = node->left;
        }
        return gap - 1;
    }
    // Add delta to the first entry's gap, fixing subtree
    // gap sums along the left spine. Caller guarantees the
    // resulting gap stays >= 1.
    static void addToFirstGap(Node* node, int64_t delta) {
        while (node) {
            node->subGap = static_cast<uint64_t>(
                static_cast<int64_t>(node->subGap) + delta);
            if (!node->left) {
                node->gap = static_cast<uint64_t>(
                    static_cast<int64_t>(node->gap) +
                    delta);
                return;
            }
            node = node->left;
        }
    }
    // Split into lo (indices < key) and hi (indices >= key),
    // both returned in canonical form (first gap relative
    // to index -1). The raw recursion keeps gaps relative
    // to the original predecessor sequence; the wrapper
    // fix-up below rebases hi's first gap exactly once.
    static void split(Node* root, uint64_t key, Node*& lo,
                      Node*& hi) {
        splitRaw(root, key, 0, lo, hi);
        if (lo && hi)
            addToFirstGap(
                hi, static_cast<int64_t>(lo->subGap));
    }
    static void splitRaw(Node* root, uint64_t key,
                         uint64_t basePlus1, Node*& lo,
                         Node*& hi) {
        if (!root) {
            lo = hi = nullptr;
            return;
        }
        uint64_t leftGap =
            root->left ? root->left->subGap : 0;
        uint64_t nodeIndex =
            basePlus1 + leftGap + root->gap - 1;
        if (key <= nodeIndex) {
            splitRaw(root->left, key, basePlus1, lo,
                     root->left);
            hi = root;
            upd(hi);
        } else {
            splitRaw(root->right, key, nodeIndex + 1,
                     root->right, hi);
            lo = root;
            upd(lo);
        }
    }
    // Merge two canonical trees where every index in lo is
    // below every index in hi. Rebasing hi's first gap from
    // "relative to -1" to "relative to lo's last entry" is
    // the only gap rewrite.
    static Node* merge(Node* lo, Node* hi) {
        if (!lo) return hi;
        if (!hi) return lo;
        addToFirstGap(hi,
                      -static_cast<int64_t>(lo->subGap));
        return mergeRaw(lo, hi);
    }
    static Node* mergeRaw(Node* lo, Node* hi) {
        if (!lo) return hi;
        if (!hi) return lo;
        if (lo->prio < hi->prio) {
            lo->right = mergeRaw(lo->right, hi);
            upd(lo);
            return lo;
        }
        hi->left = mergeRaw(lo, hi->left);
        upd(hi);
        return hi;
    }
    static bool validateNode(const Node* node,
                             const Node* parent,
                             uint64_t& gapSum,
                             uint32_t& count) {
        if (!node) return true;
        if (node->gap == 0) return false;
        if (parent && parent->prio > node->prio)
            return false;
        uint64_t leftGap = 0;
        uint32_t leftCount = 0;
        if (!validateNode(node->left, node, leftGap,
                          leftCount))
            return false;
        gapSum += leftGap + node->gap;
        count += leftCount + 1;
        uint64_t rightGap = 0;
        uint32_t rightCount = 0;
        if (!validateNode(node->right, node, rightGap,
                          rightCount))
            return false;
        gapSum += rightGap;
        count += rightCount;
        return node->subGap ==
                   leftGap + node->gap + rightGap &&
               node->subSize ==
                   leftCount + 1 + rightCount;
    }

    Node* root_ = nullptr;
    std::vector<std::unique_ptr<Node[]>> chunks_;
    size_t chunkAt_ = 0;
    size_t chunkUsed_ = 0;
    Node* freeList_ = nullptr;
    uint64_t rngState_ = 0x243f6a8885a308d3ull;
};

}  // namespace aster
