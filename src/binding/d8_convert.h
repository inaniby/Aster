// P4 D8 subset: JVM class files -> DexClass model (S4-AT-6 (a):
// common subset converted, anything outside it is a named error, never
// silently dropped; invokedynamic classes are excluded by name).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "backend-dex/dex_model.h"
#include "binding/binding.h"

namespace aster::binding {

struct D8Options {
    // Binary names excluded before conversion (the 8 invokedynamic
    // classes by default; see defaultInvokedynamicExclusions()).
    std::vector<std::string> excludedClasses;
    bool excludeInvokedynamic = true;
    // Conversion workers (2026-12-16 cold-archive-d8): 0 =
    // ASTER_T_JOBS / hardware concurrency (detail::archiveJobs).
    // Class conversion is independent per class; the decision
    // scan (duplicates, exclusions, stats) and the result order
    // stay serial, so output is identical for any job count.
    int jobs = 0;
};

struct D8Stats {
    uint32_t inputArchives = 0;
    uint32_t inputClasses = 0;
    uint32_t inputMethods = 0;
    uint32_t convertedClasses = 0;
    uint32_t convertedMethods = 0;
    uint32_t excludedClasses = 0;
    uint32_t excludedMethods = 0;
};

struct D8Result {
    std::vector<dex::DexClass> classes;
    D8Stats stats;
    std::vector<std::string> excludedClassNames;
};

// The 8 classes carrying the 21 invokedynamic references in the 48
// target archives (measured 2026-12-11; S4-AT-6 (a)).
std::vector<std::string> defaultInvokedynamicExclusions();

// Convert packaged classes from archives. Compile-only archives are
// counted as input but not converted. Throws aster::Error naming the
// class/method/opcode for anything outside the supported subset.
D8Result convertArchivesToDex(const std::vector<Archive>& archives,
                              const D8Options& options = {});

// Convert an explicit class list (same subset rules).
D8Result convertClassesToDex(const std::vector<ClassFile>& classes,
                             const D8Options& options = {});

}  // namespace aster::binding
