// Common diagnostics, file utilities and shared globals.
// P1: moved verbatim out of src/aster.cpp (no semantic change).
#pragma once

#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "cn_diagnostics.hpp"
#include "lexer/cn_lexer.hpp"

// v0.23.13-dev: one definition of the version string. The usage banner used to
// carry its own copy and drifted (it still said 0.23.12-dev while the binary
// was 0.23.13-dev), so both places now expand this macro and cannot disagree.
// (P1 backend-aarch64: moved here from src/aster.cpp so the backend, packaging
// and cli modules share it.)
#define ASTER_VERSION_STRING "0.24.0-dev"

namespace aster {

// The version string as a value: the linkers' banners and kUsage expand it
// through this constant, so they cannot disagree with the macro above.
inline constexpr const char* kVersion = ASTER_VERSION_STRING;

// Milliseconds since a steady-clock mark (build --verbose timings).
// P1: moved here from src/aster.cpp (buildApk and the CLI both use it).
inline long long msSince(std::chrono::steady_clock::time_point t0){
    return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now()-t0).count();
}
// Microseconds since a steady-clock mark (Phase 3 completion timings:
// the whole lookup is sub-millisecond, so ms resolution reads 0).
inline long long usSince(std::chrono::steady_clock::time_point t0){
    return (long long)std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now()-t0).count();
}


// The directory a path lives in, or "" when it has none. A relative path
// written inside a source file — @embed's, or `include`'s — resolves against
// the directory of the file that wrote it, which is C's rule for #include.
std::string dirNameOf(const std::string& p);

struct Error : std::runtime_error { using std::runtime_error::runtime_error; };

struct RecursionGuard {
    unsigned& d; unsigned limit; const char* what;
    RecursionGuard(unsigned& depth,unsigned maxDepth,const char* label)
        :d(depth),limit(maxDepth),what(label){
        if(++d>limit){--d;throw Error(std::string(what)+" is nested too deeply (max "+std::to_string(limit)+")");}
    }
    ~RecursionGuard(){--d;}
};

extern unsigned g_maxParseDepth;

extern unsigned g_maxLoweringDepth;

std::string readFile(const std::string& p);

// v0.23.77-dev (host adaptation): every image this compiler writes is AArch64,
// whatever the machine it was built on. On a native AArch64 host execv()
// succeeds and the fallback is never entered; on an x86 CI/dev box the kernel
// answers ENOEXEC, so the *same* image is retried under qemu-aarch64 user-mode
// emulation. `aster run` and `aster test` share this helper so both commands
// keep the same argv, exit code and binary on both kinds of host — no assertion
// is relaxed and the cross-development path stays usable. Returns only on
// failure, with errno set to the original exec error.
void execAarch64Image(const std::string& image, const std::vector<std::string>& args);

extern std::string g_srcFile;

extern std::vector<std::string> g_srcLines;

extern std::string g_diagFile;

extern const std::vector<std::string>* g_diagLinesPtr;

extern std::vector<std::string> g_diagLinesOwned;

extern const std::vector<std::string> kEmptyDiagLines;

void cnClearDiagLines();

extern bool g_cnDiagnosticActive;

extern aster_cn::Language g_cnDiagnosticLanguage;

void setSourceCache(const std::string& path, const std::string& text);

std::string expandTabs(const std::string& s, unsigned* visWidth = nullptr);

std::string loc(unsigned line, unsigned col, std::string msg);

std::string renderError(const std::string& msg);

void reportError(const std::string& msg);

struct DiagEntry {
    std::string file;
    long line = 0;
    long col = 0;
    std::string message;
    std::string level = "error";
    // Structured-diagnostics extensions (--diagnostics-json):
    // end position and diagnostic code when the producer knows
    // them, 0 / "" when it does not.
    long endLine = 0;
    long endCol = 0;
    std::string code;
    // Fix suggestion for --diagnostics-json ("" = none, emitted
    // as JSON null; the field is never omitted). Producers that
    // know a concrete fix fill it; diagSuggestionFor derives
    // one from common message shapes at emission time.
    std::string suggestion;
};

DiagEntry diagFromException(const std::string& msg);

// Span side channel for stringly-typed errors: a producer that
// throws Error(loc(line, col, msg)) but knows the node/token
// end position (and optionally a fix suggestion) notes it here
// just before throwing; diagFromException picks it up when the
// parsed line/column match, so the text diagnostic stays
// byte-identical while the JSON gains endLine/endColumn.
// Zero-width or inverted ends are dropped (unknown span).
void diagNoteSpan(long line, long col, long endLine, long endCol,
                  std::string suggestion = "");
// Source file for the next span-noted diagnostic (lowering).
void diagNoteFile(const std::string& path);

// Suggestion for one entry: the producer's own when set, else
// a rule derived from the code/message shape, else "".
std::string diagSuggestionFor(const DiagEntry& d);
// Chinese rendering of common English diagnostic messages
// (JSON message field; unknown shapes pass through unchanged).
std::string diagMessageZh(const std::string& msg);

void cnLoadDiagnosticLines(const std::string& path);

void cnNoteDiagnosticFile(const std::string& path);

void cnSetDiagnosticFile(const std::string& path);

inline uint64_t alignUp(uint64_t n,uint64_t a){return (n+a-1u)&~(a-1u);}

std::string nearestFrom(const std::string& want, const std::vector<std::string>& cands);

// Flat open-addressing string-view map (2026-12-16 cold
// codegen round 3): compileProgram's signature tables were
// unordered_map<string, ...> over ~13k functions + ~34k
// globals -- a node allocation plus a key copy per entry to
// build (in parallel slices, then a serial node-splice merge
// that rehashed every entry), and a murmur hash + node chase
// per sema/codegen lookup. This table stores slots inline in
// one vector, probes linearly and hashes a word at a time;
// keys are views into the Function/Global names, which
// outlive the tables (compileProgram locals). Iteration
// order is slot order, so callers that need a deterministic
// order sort (the unknown-name suggestion does). Load
// factor is capped at 1/2; reserve(want) sizes for `want`
// entries. Values may be pointers into the same
// Function/Global records (arg types, fn signatures), so
// building a table copies no vectors either.
inline uint64_t flatStrHash(std::string_view s) {
    uint64_t h = 0x9E3779B97F4A7C15ull ^
                 (s.size() * 0xC2B2AE3D27D4EB4Full);
    const uint8_t* p =
        reinterpret_cast<const uint8_t*>(s.data());
    size_t n = s.size(), i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        std::memcpy(&w, p + i, 8);
        h ^= w;
        h *= 0xBF58476D1CE4E5B9ull;
        h ^= h >> 27;
    }
    if (i < n) {
        uint64_t w = 0;
        std::memcpy(&w, p + i, n - i);
        h ^= w + 0x9E3779B97F4A7C15ull;
        h *= 0xBF58476D1CE4E5B9ull;
        h ^= h >> 27;
    }
    h ^= h >> 33;
    h *= 0xC2B2AE3D27D4EB4Full;
    h ^= h >> 29;
    return h;
}
template <typename Value>
struct FlatStrMap {
    struct Slot {
        std::string_view key;
        Value value{};
        bool used = false;
    };
    std::vector<Slot> slots;
    size_t count_ = 0;
    size_t size() const { return count_; }
    bool empty() const { return count_ == 0; }
    void reserve(size_t want) {
        size_t cap = 16;
        while (cap < want * 2) cap *= 2;
        if (cap <= slots.size()) return;
        rehash(cap);
    }
    void rehash(size_t cap) {
        std::vector<Slot> old = std::move(slots);
        slots.assign(cap, Slot());
        count_ = 0;
        for (auto& sl : old)
            if (sl.used)
                insertRaw(sl.key, std::move(sl.value));
    }
    void insertRaw(std::string_view key, Value value) {
        size_t mask = slots.size() - 1;
        size_t at = flatStrHash(key) & mask;
        while (slots[at].used) at = (at + 1) & mask;
        slots[at].key = key;
        slots[at].value = std::move(value);
        slots[at].used = true;
        count_++;
    }
    // Insert or overwrite: the unordered_map operator[]
    // result, so a duplicate name keeps the last definition.
    void insertOrAssign(std::string_view key, Value value) {
        if ((count_ + 1) * 2 > slots.size())
            rehash(slots.empty() ? 16 : slots.size() * 2);
        size_t mask = slots.size() - 1;
        size_t at = flatStrHash(key) & mask;
        while (slots[at].used) {
            if (slots[at].key == key) {
                slots[at].value = std::move(value);
                return;
            }
            at = (at + 1) & mask;
        }
        slots[at].key = key;
        slots[at].value = std::move(value);
        slots[at].used = true;
        count_++;
    }
    // Insert if absent (set semantics: a duplicate name
    // never clears an earlier entry).
    void insert(std::string_view key) {
        if ((count_ + 1) * 2 > slots.size())
            rehash(slots.empty() ? 16 : slots.size() * 2);
        size_t mask = slots.size() - 1;
        size_t at = flatStrHash(key) & mask;
        while (slots[at].used) {
            if (slots[at].key == key) return;
            at = (at + 1) & mask;
        }
        slots[at].key = key;
        slots[at].value = Value{};
        slots[at].used = true;
        count_++;
    }
    const Value* find(std::string_view key) const {
        if (slots.empty()) return nullptr;
        size_t mask = slots.size() - 1;
        size_t at = flatStrHash(key) & mask;
        while (slots[at].used) {
            if (slots[at].key == key)
                return &slots[at].value;
            at = (at + 1) & mask;
        }
        return nullptr;
    }
    size_t count(std::string_view key) const {
        return find(key) ? 1 : 0;
    }
};

std::string nearestDeclared(const std::string& want, const FlatStrMap<size_t>& names);

extern std::map<std::string,std::string> g_buildDeps;

extern std::set<std::string> g_cnEmittedFieldAccesses;

} // namespace aster
