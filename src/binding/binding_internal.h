// Internal helpers shared by the binding module translation units.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <exception>
#include <string>
#include <thread>
#include <vector>

#include "binding/binding.h"

namespace aster::binding::detail {

// SHA-256 hex digest (self-written; no external crypto dependency).
std::string sha256Hex(const uint8_t* data, size_t size);
inline std::string sha256Hex(const std::vector<uint8_t>& bytes) {
    return sha256Hex(bytes.data(), bytes.size());
}

// Worker count for the cold archive / D8 paths (2026-12-16
// cold-archive-d8): ASTER_T_JOBS when set (the serial control,
// =1), else hardware concurrency capped at 8 -- the same rule
// the driver's tapkJobs() applies, mirrored here so the binding
// module needs no driver callback. Callers gate on input size:
// small archives already load in parallel across dependency
// slots in the driver, so only a large archive (android.jar is
// ~10 MB / ~6k classes, the cold critical path) fans out
// internally.
int archiveJobs();

// Run fn(i) for i in [0,n) on up to `jobs` threads with dynamic
// grain grabbing (entry/class costs are skewed). fn writes only
// its own slot; merges stay serial in index order, so results
// are identical for any job count. On an exception no new
// grains are grabbed, in-flight items finish, and the
// lowest-index exception is rethrown -- the error the serial
// loop reported first. Thread-creation refusal just leaves
// fewer workers; the remaining grabs cover the range.
template <typename Fn>
void parallelForItems(size_t n, int jobs, Fn&& fn) {
    if (jobs <= 1 || n < 64) {
        for (size_t i = 0; i < n; i++) fn(i);
        return;
    }
    size_t workers = std::min<size_t>(static_cast<size_t>(jobs), n);
    std::vector<std::exception_ptr> errors(n);
    std::atomic<size_t> next{0};
    std::atomic<bool> stop{false};
    auto runWorker = [&] {
        for (;;) {
            if (stop.load(std::memory_order_relaxed)) return;
            size_t begin = next.fetch_add(8, std::memory_order_relaxed);
            if (begin >= n) return;
            size_t end = std::min(n, begin + 8);
            for (size_t i = begin; i < end; i++) {
                try {
                    fn(i);
                } catch (...) {
                    errors[i] = std::current_exception();
                    stop.store(true, std::memory_order_relaxed);
                    return;
                }
            }
        }
    };
    std::vector<std::thread> threads;
    threads.reserve(workers - 1);
    for (size_t c = 1; c < workers; c++) {
        try {
            threads.emplace_back(runWorker);
        } catch (...) {
        }
    }
    runWorker();
    for (auto& w : threads) w.join();
    for (auto& e : errors)
        if (e) std::rethrow_exception(e);
}

// One ZIP entry, decompressed.
struct ZipEntry {
    std::string name;
    std::vector<uint8_t> bytes;
};

// Read a ZIP archive (stored + deflate; self-written inflate, no zlib).
// `origin` names the archive in diagnostics. With jobs > 1 the
// entries inflate in parallel into index slots (entry order and
// the first reported error are unchanged). Throws aster::Error.
std::vector<ZipEntry> readZip(const std::vector<uint8_t>& bytes,
                              const std::string& origin, int jobs = 1);

// Read a whole file; throws aster::Error naming the path.
std::vector<uint8_t> readFileBytes(const std::string& path);

bool endsWith(const std::string& s, const std::string& suffix);
bool endsWithNoCase(const std::string& s, const std::string& suffix);
std::string toLowerAscii(std::string s);

// Descriptor of a binary name: "a/b/C" -> "La/b/C;"; array and
// primitive descriptors pass through unchanged.
std::string descriptorOf(const std::string& binaryName);

// Width in words of one field descriptor at `pos`; advances pos past it.
// Throws aster::Error on a malformed descriptor.
int descriptorWidth(const std::string& descriptor, size_t& pos,
                    const std::string& context);

// Parameter word count of a method descriptor (excluding `this`).
int methodParamWords(const std::string& descriptor,
                     const std::string& context);
// Return type descriptor of a method descriptor ("V", "I", "La/b;", ...).
std::string methodReturnType(const std::string& descriptor,
                             const std::string& context);

}  // namespace aster::binding::detail
