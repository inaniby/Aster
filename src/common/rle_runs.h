// Uniform run-length encoding of a dense array, with a sparse
// exception overlay.
//
// A long stretch of equal values is stored once, as a run
// (value + length), instead of once per element. On top of the
// runs sits a sparse overlay: individual indices whose effective
// value differs from the run covering them. That keeps the common
// case (long uniform stretches, a handful of odd indices) compact
// while still answering "value at i" and "walk the uniform
// segments in order" without expanding the array.
//
// Invariants:
//   - runs_ are in index order, contiguous, non-empty, and no two
//     neighbours share a value (appending merges into the tail).
//   - exceptions_ are sorted by index, unique, and each value
//     differs from the base (run) value at its index; setting an
//     exception equal to the base value removes it instead.
//   - size_ is the total number of elements covered by the runs.
//
// Written for the bootstrap materialise live-state array
// (src/aster.cpp): hundreds of 0/1/2 flags in long uniform
// stretches (43 runs over 494 items on the template fixture),
// where slot generation can skip a whole dead run in O(1)
// instead of visiting every element, and the sparse extern
// stubs (2) ride as exceptions over the 0/1 base runs.
#pragma once

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <utility>
#include <vector>

namespace aster {

template <typename T>
class RleRuns {
 public:
    // One uniform stretch of the base array.
    struct Run {
        T value;
        std::size_t begin;
        std::size_t length;
        bool operator==(const Run& o) const {
            return value == o.value && begin == o.begin &&
                   length == o.length;
        }
        bool operator!=(const Run& o) const { return !(*this == o); }
    };
    // One maximal uniform stretch of the effective array (base
    // runs with exceptions applied); same shape as Run.
    using Segment = Run;

    RleRuns() = default;

    // Build from a dense array. data may be null when n == 0.
    static RleRuns fromArray(const T* data, std::size_t n) {
        RleRuns r;
        r.build(data, n);
        return r;
    }
    static RleRuns fromVector(const std::vector<T>& v) {
        return fromArray(v.data(), v.size());
    }

    // Replace the contents with the encoding of a dense array,
    // dropping any exceptions.
    void build(const T* data, std::size_t n) {
        runs_.clear();
        exceptions_.clear();
        size_ = 0;
        for (std::size_t i = 0; i < n; i++) {
            if (!runs_.empty() && runs_.back().value == data[i]) {
                runs_.back().length++;
            } else {
                runs_.push_back(Run{data[i], i, 1});
            }
        }
        size_ = n;
    }

    void clear() {
        runs_.clear();
        exceptions_.clear();
        size_ = 0;
    }

    // Append a uniform stretch at the end, merging into the tail
    // run when the value matches. A zero length is a no-op.
    void appendRun(const T& value, std::size_t length) {
        if (length == 0) return;
        if (!runs_.empty() && runs_.back().value == value) {
            runs_.back().length += length;
        } else {
            runs_.push_back(Run{value, size_, length});
        }
        size_ += length;
    }

    // Append another encoding after this one. The boundary runs
    // merge when they share a value; the other's exceptions shift
    // by the current size and stay valid because the base value
    // under each of them is unchanged.
    void append(const RleRuns& other) {
        std::size_t base = size_;
        for (const Run& run : other.runs_)
            appendRun(run.value, run.length);
        for (const auto& e : other.exceptions_)
            exceptions_.push_back(
                std::make_pair(base + e.first, e.second));
    }
    static RleRuns concat(const RleRuns& a, const RleRuns& b) {
        RleRuns r = a;
        r.append(b);
        return r;
    }

    std::size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }
    std::size_t runCount() const { return runs_.size(); }
    std::size_t exceptionCount() const { return exceptions_.size(); }
    const std::vector<Run>& runs() const { return runs_; }

    // Base-run iteration, in index order.
    typename std::vector<Run>::const_iterator begin() const {
        return runs_.begin();
    }
    typename std::vector<Run>::const_iterator end() const {
        return runs_.end();
    }

    // The base run covering index i (exceptions ignored).
    const Run& runAt(std::size_t i) const {
        checkIndex(i);
        // First run starting after i, stepped back one.
        std::size_t lo = 0, hi = runs_.size();
        while (lo < hi) {
            std::size_t mid = lo + (hi - lo) / 2;
            if (runs_[mid].begin <= i)
                lo = mid + 1;
            else
                hi = mid;
        }
        return runs_[lo - 1];
    }

    // Base value at i, ignoring any exception there.
    T baseAt(std::size_t i) const { return runAt(i).value; }

    // Effective value at i: the exception if one is set there,
    // otherwise the covering run's value.
    T at(std::size_t i) const {
        checkIndex(i);
        auto it = exceptionLowerBound(i);
        if (it != exceptions_.end() && it->first == i)
            return it->second;
        return runAt(i).value;
    }

    bool hasException(std::size_t i) const {
        auto it = exceptionLowerBound(i);
        return it != exceptions_.end() && it->first == i;
    }

    // Set the effective value at i without touching the runs.
    // Setting it back to the base value removes the exception.
    void setException(std::size_t i, const T& value) {
        checkIndex(i);
        auto it = exceptionLowerBound(i);
        bool present =
            it != exceptions_.end() && it->first == i;
        if (value == baseAt(i)) {
            if (present) exceptions_.erase(it);
            return;
        }
        if (present)
            it->second = value;
        else
            exceptions_.insert(it, std::make_pair(i, value));
    }

    // Remove the exception at i, if any. Returns whether one was
    // present.
    bool clearException(std::size_t i) {
        auto it = exceptionLowerBound(i);
        if (it == exceptions_.end() || it->first != i)
            return false;
        exceptions_.erase(it);
        return true;
    }

    // Walk the maximal uniform segments of the effective array in
    // index order, calling fn(Segment) for each. Exceptions split
    // the base run they sit in; neighbouring pieces with the same
    // value (an exception matching the next run, consecutive
    // exceptions, ...) coalesce into one segment, so the segments
    // are exactly the runs a fresh build of the effective array
    // would produce.
    template <typename Fn>
    void forEachSegment(Fn&& fn) const {
        Segment pending{};
        bool have = false;
        auto emit = [&](const T& value, std::size_t begin,
                        std::size_t length) {
            if (length == 0) return;
            if (have && pending.value == value &&
                pending.begin + pending.length == begin) {
                pending.length += length;
                return;
            }
            if (have) fn(pending);
            pending = Segment{value, begin, length};
            have = true;
        };
        std::size_t e = 0;
        for (const Run& run : runs_) {
            std::size_t pos = run.begin;
            std::size_t runEnd = run.begin + run.length;
            while (e < exceptions_.size() &&
                   exceptions_[e].first < runEnd) {
                std::size_t idx = exceptions_[e].first;
                if (idx > pos)
                    emit(run.value, pos, idx - pos);
                emit(exceptions_[e].second, idx, 1);
                pos = idx + 1;
                e++;
            }
            if (pos < runEnd)
                emit(run.value, pos, runEnd - pos);
        }
        if (have) fn(pending);
    }

    std::size_t segmentCount() const {
        std::size_t n = 0;
        forEachSegment([&](const Segment&) { n++; });
        return n;
    }

    // Expand back to the dense effective array.
    std::vector<T> expand() const {
        std::vector<T> out;
        out.reserve(size_);
        forEachSegment([&](const Segment& s) {
            out.insert(out.end(), s.length, s.value);
        });
        return out;
    }

    bool operator==(const RleRuns& o) const {
        return size_ == o.size_ && runs_ == o.runs_ &&
               exceptions_ == o.exceptions_;
    }
    bool operator!=(const RleRuns& o) const { return !(*this == o); }

 private:
    void checkIndex(std::size_t i) const {
        if (i >= size_)
            throw std::out_of_range("RleRuns index out of range");
    }
    typename std::vector<std::pair<std::size_t, T>>::const_iterator
    exceptionLowerBound(std::size_t i) const {
        return std::lower_bound(
            exceptions_.begin(), exceptions_.end(), i,
            [](const std::pair<std::size_t, T>& e, std::size_t v) {
                return e.first < v;
            });
    }
    typename std::vector<std::pair<std::size_t, T>>::iterator
    exceptionLowerBound(std::size_t i) {
        return std::lower_bound(
            exceptions_.begin(), exceptions_.end(), i,
            [](const std::pair<std::size_t, T>& e, std::size_t v) {
                return e.first < v;
            });
    }

    std::vector<Run> runs_;
    std::vector<std::pair<std::size_t, T>> exceptions_;
    std::size_t size_ = 0;
};

}  // namespace aster
