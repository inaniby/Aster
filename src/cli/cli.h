// P1 cli: driver helpers moved verbatim out of src/aster.cpp (no semantic
// change). Declarations live here so aster.cpp (which keeps main() and
// the completion / bilingual-build / daemon driver code) keeps calling
// them unqualified through its global `using namespace aster;`.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace aster {

// ---- Parallel per-TU builds (v0.23.85-dev) ----
// Why processes, not threads: one TU's compile mutates process-global
// registries that the next TU rebuilds from scratch — g_structs /
// g_structIndex / g_enums / g_enumConsts / g_typeAlias (the Parser and
// cnProgramToAster clear and re-fill them per TU), g_buildDeps,
// g_srcFile / g_srcLines, g_diagFile / g_diagLinesPtr, and dozens of g_cn*
// tables (cnProgramToAster clears them all at its entry). Running two
// TUs in one process would interleave those tables and cross-wire struct
// ids. Making them all thread_local is a whole-compiler refactor; a
// forked worker per TU is the isolation instead: the child inherits the
// already-parsed merged program (no re-parse), compiles exactly one TU
// through the same cached*ProjectObject entry point the serial loop
// uses, and hands one framed record back through a pipe. The parent
// never compiles while workers run, so no shared state is ever touched
// concurrently; .o bytes depend only on (source, flags, pool salt), so
// they are identical to the serial build's.
//
// Determinism: results are delivered to the caller in source order
// (head-of-line: result i is delivered only after all j<i were), so
// link order, compiled/reused counts and --verbose lines match the
// serial run. A worker's --verbose time is measured in the child and
// printed by the parent, one whole line at a time, so lines never
// interleave. The first failure in source order is the one reported:
// the child renders the diagnostic with renderError() (its own
// source-line globals are set) and the parent prints those exact bytes
// and exits 1, like the serial throw to main's handler. A worker that
// dies without a record (signal, OOM) is reported as a worker failure
// for that source. All workers are awaited before reporting, so no
// orphan compile outlives the build; a failed build may leave .o files
// for TUs past the failing one (valid, content-hash-checked cache
// entries — the next build reuses them, as it reuses the ones a serial
// failure leaves behind for earlier TUs).
struct TuWorkResult {
    std::string objPath;   // "" when the TU defines nothing emittable
    bool compiled = false; // true: compiled this run; false: reused from cache
    long long ms = 0;      // worker-side compile time, for the --verbose line
    std::string error;     // rendered diagnostic (renderError text) when the TU failed
    // Phase 0: sha256 of the .o bytes (reused from the cache check or the
    // fresh compile above), for the no-change APK fingerprint. "" when the
    // worker reported no result (e.g. it died) — the parent then treats
    // the fingerprint as unavailable and takes the normal path.
    std::string objHash;
    // Phase 2: this TU's fresh references, serialised (declSerializeRefs),
    // "" when the TU was reused or decl invalidation is off. Trailing like
    // objHash, so a record without it still parses.
    std::string declRefs;
};

// Pipe framing shared by runTuJobs and the daemon worker
// (daemonRunBuildWorker in aster.cpp frames its result the same way).
bool tuWriteAll(int fd, const char* data, size_t len);
bool tuReadAll(int fd, char* data, size_t len);
void tuPutU32(std::string& out, uint32_t v);
void tuPutField(std::string& out, const std::string& s);
uint32_t tuGetU32(const char* p);
std::string tuSerializeResult(const TuWorkResult& r);
bool tuParseResult(const std::string& payload, TuWorkResult& r);

// CLI numbers are plain decimal and must fit the field they configure. atoi
// would read "12x" as 12, accept "-1", and wrap values above INT_MAX, so an
// option that silently becomes a different number is rejected instead.
bool parseCliUInt(const char* s, uint64_t max, uint64_t& out);

std::string canonicalCliCommand(const std::string& command);

// Default worker count: online CPUs, clamped to [1, 32]. Deliberately
// not capped at the phone's 8: a many-core host building a big project
// wants more, and --jobs 1 restores the serial build as the escape hatch.
unsigned defaultJobsCount();

bool parseJobsValue(const char* s, unsigned& out);

bool runTuJobs(const std::vector<std::function<TuWorkResult()>>& jobs,
                      unsigned jobsCount,
                      const std::function<void(size_t, const TuWorkResult&)>& onResult,
                      std::string& firstError,
                      const std::vector<std::string>& names);

} // namespace aster
