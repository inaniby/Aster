// Common diagnostics, file utilities and shared globals.
// P1: moved verbatim out of src/aster.cpp (no semantic change).
#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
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
};

DiagEntry diagFromException(const std::string& msg);

void cnLoadDiagnosticLines(const std::string& path);

void cnNoteDiagnosticFile(const std::string& path);

void cnSetDiagnosticFile(const std::string& path);

inline uint64_t alignUp(uint64_t n,uint64_t a){return (n+a-1u)&~(a-1u);}

std::string nearestFrom(const std::string& want, const std::vector<std::string>& cands);

std::string nearestDeclared(const std::string& want, const std::unordered_map<std::string, size_t>& names);

extern std::map<std::string,std::string> g_buildDeps;

extern std::set<std::string> g_cnEmittedFieldAccesses;

} // namespace aster
