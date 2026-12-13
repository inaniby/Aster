// P4 DEX emitter + multidex partition. Written from the DEX format
// specification against the DexClass model; tiecc's backend-dex is a
// behavioural reference only (S4-AT-19 (a): no code copied).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "backend-dex/dex_model.h"
#include "common/common.h"

namespace aster::dex {

// Exact reference-table sizes a class set would produce in one DEX.
DexRefCounts countDexRefs(const std::vector<DexClass>& classes);

// Emit one dex 038 file. Throws aster::Error on a malformed model or a
// reference table over the u16 index limit; never truncates silently.
DexFile emitDexFile(const std::vector<DexClass>& classes,
                    uint32_t dexVersion = 38);

// Partition into DEX-sized groups. Classes named in mainClassNames
// (binary names) are forced into the first group; every group stays at
// or under maxRefs for types/protos/fields/methods. Deterministic for
// a given input order. Throws when one class alone exceeds the limit
// or the forced main set does.
std::vector<std::vector<DexClass>> partitionDexClasses(
    const std::vector<DexClass>& classes,
    const std::vector<std::string>& mainClassNames,
    uint32_t maxRefs = 65535);

// DEX class pruning (dex-gc): reachability from named roots over
// the reference graph one class contributes to a DEX file
// (superclass/interfaces, field/method descriptors, code fixups,
// exception-handler types, annotations incl. Signature/Throws/
// EnclosingClass/MemberClasses values, static constant values).
// String constants are reflection edges: a string exactly naming a
// defined class (dotted, slash or descriptor form) or embedding a
// descriptor (generic Signature text) keeps that class, because
// Class.forName / layout inflation / fragment restore resolve such
// names at runtime with no static reference. An inner class also
// keeps its outer class. Methods of a kept class are all retained:
// virtual/interface dispatch, framework callbacks, JNI name lookup
// and reflection reach methods no static edge names, so method
// pruning inside a kept class would need keep rules this pass does
// not have. A root that is not defined in the class set is an
// error naming the root (fail-closed: never silently ship a package
// whose entry class was pruned or never existed).
struct DexGcReport {
    size_t totalClasses = 0;
    size_t keptClasses = 0;
    size_t rootClasses = 0;
    // Kept only through a string-constant (reflection) edge.
    size_t reflectionKept = 0;
    std::vector<std::string> prunedNames;  // binary names, input order
};
struct DexGcResult {
    std::vector<DexClass> classes;  // kept, input order preserved
    DexGcReport report;
};
DexGcResult pruneDexClasses(std::vector<DexClass> classes,
                            const std::vector<std::string>& rootBinaryNames);

// Partition + emit. classes[0] of the result is classes.dex.
std::vector<DexFile> emitDexFiles(
    const std::vector<DexClass>& classes,
    const std::vector<std::string>& mainClassNames,
    uint32_t maxRefs = 65535, uint32_t dexVersion = 38);

}  // namespace aster::dex
